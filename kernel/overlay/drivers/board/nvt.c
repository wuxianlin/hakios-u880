/*
 * A touch screen on I2C: a Novatek controller of the NT36xxx family (NT36523, NT36525, NT36526, NT36672A, NT36772 and
 * their relatives; what they say and how sure this file is of it: board/nvt_report.h), as a source of touches for
 * /dev/hakios-touch (sys/board/input.h). Where the chip is, its address, its interrupt and reset, how many fingers it
 * reports and the largest coordinates are the board's touch-i2c { } (board/board.h), on a board that lists "touch-nvt".
 *
 * Written for the Alldocube U880's NT36523N (the "u880" port), from Novatek's own Linux driver for the
 * family (nt36xxx.c, which the tablet's Android driver nvt_ts_u880 is) and what Android said of the chip there: its
 * firmware version, its 1600 x 2560 panel, that it needs no firmware uploaded (its probe reads the version and goes on).
 * First seen on a tablet: the port's own Alldocube U880, 2026-12-05 -- the standard bring-up with touchscreen=1, the
 * chip answering one millisecond after its reset and its reports read. What had kept it silent was the bus's first bit
 * (board/i2c_gpio.h), not the chip.
 *
 *   I2C        done by hand (board/i2c_gpio.h) on the board's two pins, taken for each transaction and given back as
 *              they were found: this kernel drives no serial engine as I2C. At 100 kHz; or, where nvt_i2c_khz says so, by the
 *              hand's fast way -- for the Alldocube U880 mainline's card runs this bus at 400 kHz, "the 100 kHz default
 *              could not keep up with ~350 IRQs/s x 60 bytes (clumped drags, lost taps)", and a report read in 7 ms
 *              was one the chip no longer held (runs 95 to 97 of 2026-12-06)
 *   interrupt  the chip's INT: its rising edge says a report is waiting, as the mainline port's driver takes it at its
 *              interrupt (the tablet's device tree says IRQ_TYPE_EDGE_RISING). Since 2026-12-17 (nvt_wait=2) the pin's
 *              detector latches the edge and routes it to the processor as the pin controller's one interrupt: the
 *              thread sleeps until it comes -- for half a millisecond at a time with a finger down, so that an edge no
 *              interrupt tells of is at most that late --, and reads the chip at once: with a finger down at every edge,
 *              with nobody down at the first; and when no edge comes for 8 ms reads all the same (the safety read, for
 *              a chip whose line stopped rising). Before that (nvt_wait=0 still): the line looked at every 20 us from 200 us
 *              after the read before, a core spun for as long as a finger was down, and read all the same after 2 ms
 *              (the fast bus) without a rise. With nobody down a look every 8 ms: a read when the line is high, and
 *              with the edges latched every 64th look whatever it says (nvt_latch)
 *   power      the chip's two supplies when the board's touch-i2c { } names them -- regulators the firmware's resource
 *              manager switches on a vote, asked for as board/ft5x06.c asks (io_supply, analog_supply,
 *              analog_millivolts) -- and nothing when it names none: the chip is powered with the panel then. The U880
 *              names none: its chip's only supply is the panel's vddio, and the L11 and L16 (1.8 V and 2.9 V of the
 *              PMXR2230) its board file once voted for are nobody's -- on in Android with no consumer of Linux's, off
 *              as the boot chain leaves them --, and the chip answered the same with them off and on (2026-12-05)
 *   reset      the chip's reset pin; and, when the chip does not come up from the pin alone, Novatek's reset command
 *
 * Nothing is ever written into the chip but what Novatek's driver writes to read it -- the page it is read through (three
 * bytes) and, if need be, the reset command (two) -- unless nvt_fw asks for the firmware: the driver expects a
 * controller that already runs its firmware, which the NT36523N does from its own flash after a reset (as its Android
 * driver's probe finds it, before that driver's own download runs). With nvt_fw the chip's flash is asked what it holds
 * through the chip's boot loader, and the board's firmware file written into it when it is not that (the firmware's
 * section below: what Android's driver does at every boot).
 *
 * Nothing here is done unless a boot-arg asks for it:
 *
 *   touchscreen=1   the chip reset and its firmware asked, then its reports read and its touches posted
 *   touchscreen=-1  only looks: the pins as the firmware left them, and what the chip says as it was left (unpowered
 *                   or held in reset it says nothing, which is said). Nothing configured, powered or written
 *   touch_flip=N    bit 0 mirrors the touches left to right, bit 1 top to bottom (as the other touch drivers)
 *   nvt_all_slots=1 nothing more is done for it since 2026-12-05: every record of a report is read at every look, as the
 *                   mainline port's driver reads a frame (it is kept so that an image made with it still boots)
 *   nvt_wait_ms=N   how long the chip is asked after its first reset, the lines untouched meanwhile (20 s): a chip
 *                   whose boot takes longer than a reset's (the U880's was taken for one's until 2026-12-05: it
 *                   answers one millisecond after its reset, once the bus's first bit is right)
 *   nvt_fw=N        the firmware: 1 the chip's flash asked what it holds, the board's file written when it is not that;
 *                   2 written whatever it holds (a download is half a minute and more); 3 the chip's id asked, as its
 *                   driver's probe asks it, and nothing more; 4 its checksums and its id asked, nothing written
 *
 * The bring-up is made in steps, each said in the log before it is made. Boot-arg nvt_steps=N stops after the first N:
 *   1  the pins as they were found (reads of the pin controller only)
 *   2  the interrupt's pin an input, the chip held in reset
 *   3  the reset let go, the chip's address found, and the chip waited for (its reset state, or Novatek's reset
 *      command and the state again)
 *   4  its firmware's information and its project id read (the first page writes and reads beyond the event buffer);
 *      with nvt_fw, its flash asked and the file written when it is to be, then the information read again
 *   5  its reports read, from here on
 * At touchscreen=-1 steps 1 and a part of 4 are made, with nothing written.
 *
 * What a look costs: the bus is driven by hand at 100 kHz at most with a core spun for it (i2c_gpio.h), and every
 * report is read whole, 65 bytes, some 6 ms (2.2 ms by the fast way at 400 kHz). With nobody down a look every 8 ms, a
 * read when the line is high and, the edges latched, one every half second whatever it says: next to nothing. With a
 * finger down a read at every edge of the line, and one in 8 ms without: on the Alldocube U880 a read's time in every
 * ten (nvt_irq_test=1's window says how much). Until 2026-12-17 a core was spun for as long as the finger was: the
 * line waited for spinning, the chip read all the same after every 2 ms -- three reads of a gesture's every report,
 * two of them the one before's --, and the edge a read at the line high left latched was taken for a new one: a
 * second read of every report. A serial engine as I2C would cost a hundredth of the reads (as board/ft5x06.c says of
 * the serial engine for its own): the next thing to write.
 *
 * A report is read whole and tells of changes only, as the mainline port's driver reads one: a finger is lifted when a
 * record of its own says so, and by nothing else -- not by a report without it, not by a while without any (on the
 * Alldocube U880 the chip's buffer reads all ones whenever nothing is pending: run 60 of 2026-12-05) -- unless the
 * run was given nvt_lift_ms=N. What is read with nothing pending, or without its checksum, is not a report, and nothing
 * is made of it. The last looks -- the last 8 with a finger in them, the last 24 of any kind -- are kept, each as it
 * began and what it read, and said at a gesture's end, three times a run at most (the trace): for the Alldocube U880,
 * where a look every 14 ms read every move of a swipe and not one of its last records, the ones saying the finger up
 * (runs 95 and 96 of 2026-12-06), what the chip gives at a gesture's end is to be seen. What is left of this driver's own
 * is for a chip that stops answering on the bus: its fingers are lifted after a quarter of a second of that (LIFT_US),
 * and after TROUBLE_LOOKS looks of it the chip is reset again, at most three times (forgotten after a minute without
 * trouble); the fourth time the polling ends.
 *
 * When bring-up fails, when the polling gives up, when nvt_steps stops it, and at the run's end (and on a panic's way
 * out, hakios_nvt_quiesce()) the pins this driver configured are as they were found, after the votes for the supplies
 * this driver asked for are withdrawn (the chip is unpowered then, as the run found it). The bus's pins are as they were
 * found after every transaction; a
 * transaction the run's end cut off is ended there, and a data line the chip then still holds is clocked free.
 *
 * Timings: the reset is held low 10 ms (Novatek's driver asks for a few); the chip's address is then asked for
 * every 10 ms for up to two seconds (it boots its firmware from its flash: the U880's chip takes a while, address_wait()),
 * and as long again after each of two more resets, made with the interrupt's line driven low and then high through it
 * (reset_with_line(): the way into a chip's boot loader, where its firmware is downloaded -- the U880's chip comes up
 * in none of them as yet);
 * the chip is asked its reset state every 10 ms: after its pin's reset until the baseline is made (0xA2 on; two
 * seconds at the most, for a cold reset's), up to a hundred times after the reset command (Novatek's
 * nvt_check_fw_reset_state), and 35 ms are waited after the command (its nvt_bootloader_reset).
 */
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/systm.h>

#include "kernel.h"
#include "board.h"
#include "log.h"
#include "nvt_report.h"

static vm_offset_t tlmm;

/*
 * The thread and the run's end (hakios_nvt_quiesce()): the thread holds `busy' around everything it does with the
 * chip and begins nothing once `leaving' is set; `on_bus' is set from just before it takes the bus's pins until it has
 * given them back, so that the run's end knows a transaction was cut off in its middle.
 */
static bool leaving, busy, on_bus;
static bool started;                    /* a thread was started: there may be something to put back */

/* every line to the loader's log as well (and to the console when that may be written) */
HAKIOS_DEFINE_SAY(!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST) && ml_get_interrupts_enabled())

#include "mmio.h"
#include "time.h"

#define wait_ms(ms)             hakios_wait_ms((ms), __atomic_load_n(&leaving, __ATOMIC_SEQ_CST))   /* (spun on the way out) */

#define POLL_MS                 8       /* a look at the chip every so often */
#define IDLE_LOOKS              2       /* ... with nobody down: a read on every second look (16 ms) */
#define IDLE_LOOKS_LATCHED      64      /* ... with the line's edges latched (nvt_latch=1): the chip is read as its line rises, and this
                                         * read is for a rise that none saw, every 64th look (half a second). At every second look it was
                                         * 13 of every 100 samples of the kernel's threads at an idle home screen, a report read by hand on the
                                         * bus (2026-12-15, the Alldocube U880, run 644) */
/*
 * With a finger down the chip is read as the mainline port's driver reads it, at the moment its line rises (its interrupt is the
 * line's rising edge): the line is looked at every LINE_STEP_US from LINE_GAP_US after the read before, and when it has not risen
 * within LINE_WAIT_US the chip is read all the same -- a look every LINE_WAIT_US and a read's time then, no slower than the
 * POLL_MS sleep was (run 96 of 2026-12-06: a look every 14 ms read every move of a swipe and not one of its last records).
 */
#define LINE_WAIT_US            8000
#define LINE_WAIT_FAST_US        2000    /* the same by the fast way: a read every 2.3 ms and this, within half of the chip's 6.95 ms */
#define LINE_SLEEP_US            500     /* nvt_wait=1: asleep so long between looks at the line and its latch */
#define IRQ_FOREIGN_MOST         4       /* the pin controller's interrupt so many times in a row with nothing of this pin's: not slept on any more */
#define IRQ_TEST_WINDOW_FIRST   30       /* nvt_irq_test=1: from this look to IRQ_TEST_WINDOW_LAST the thread waits as with a finger down */
#define IRQ_TEST_WINDOW_LAST     230
#define LINE_STEP_US            20
#define LINE_GAP_US             200
#define TRACE_LOOKS             24      /* the looks kept for the log, the last of any kind ... */
#define TRACE_FINGER_LOOKS      8       /* ... and the last with a finger in them */
#define TRACE_SILENT_US         400000  /* with a finger down and no report with a finger in it for so long: the looks said, once a gesture */
#define TRACE_MOST              3       /* ... at most so many times a run */
#define TRACE_UP                1       /* ... a record said the last finger up */
#define TRACE_QUIET             2       /* ... nothing with a finger in it came for TRACE_SILENT_US */
#define TRACE_LIFT_MS           3       /* ... nvt_lift_ms said the fingers up */
#define TRACE_RELEASED          4       /* ... the chip could no longer be asked */
#define LIFT_US                 250000  /* the chip not answering on its bus for so long with a finger down: lifted */
#define TROUBLE_LOOKS           500     /* so many looks in a row the chip has not answered on its bus: it is reset (the mainline port's
                                         * driver never resets it; until 2026-12-05 this was 125 looks without a report, which on the
                                         * Alldocube U880 is every look with nothing pending) */
#define TROUBLE_RESETS          3       /* ... so many times, and the next time the polling ends */
#define TROUBLE_FORGOTTEN_US    (60 * 1000000ull)
#define RESET_LOW_MS            10
#define RESET_STATE_TRIES       100     /* Novatek's driver: 100 tries, 10 ms apart */
#define RESET_STATE_GAP_MS      10
#define RESET_READY_TRIES      200     /* after the pin's reset: how long the baseline is waited for, 2 s (run 33 of 2026-12-05: a
                                       * second of 0xff from a chip whose state was still 0xa1) */
#define AFTER_COMMAND_MS        35      /* Novatek's nvt_bootloader_reset: "need 35ms delay after bootloader reset" */
#define ADDRESS_WAIT_MS         2000    /* how long the chip is asked for after a reset, each time it is given one */
#define IDENTITY_TRIES          10
#define IDENTITY_GAP_MS         100

/* ---- pins (TLMM) ------------------------------------------------------------------------------------- */

#define TLMM_PHYS               (hakios_board()->pins.tlmm)     /* the SoC file's pins { } */
#define HAKIOS_TLMM             tlmm
#include "tlmm.h"                    /* a pin's two registers, and the four things done with them */

/* ---- TEMPORARY, the U880's bring-up (2026-12-03): nvt_pmic_snoop=1 ------------------------------------------------
 * Every PMIC peripheral's type and its registers 0x40 to 0x4F (the enables, modes and voltages of the regulators, GPIOs and
 * MPPs), read through the arbiter and said in the log, to be compared with what Android leaves there: the touch chip of
 * the U880 answered nothing here and everything in Android, and nothing in Android's device tree says what powers it
 * (found so, 2026-12-03: its two rails are the resource manager's to switch). Reads only: to be removed. */
#ifndef HAKIOS_MMIO_TEST
#include "spmi.h"                    /* the PMIC arbiter: board/spmi.h (hakios_spmi_lock() is sys/board/input.h's) */

static uint32_t pmic_snoop;          /* nvt_pmic_snoop=1: after step 2's votes, that their effect is seen */
static uint32_t scan_asked;          /* nvt_scan=1: once nobody answers, every address of the bus is asked; 2, 3: explore() */
static uint32_t drain_ms = 30000;     /* nvt_drain_ms=N: nvt_scan=10, how long the chip's four lines are driven low */
static uint32_t panel_off_ms = 300;   /* nvt_panel_off_ms=N: nvt_scan=11, how long the panel is off before the chip is asked */
static bool chip_supplies_cycled;      /* nvt_scan=12: the chip's own two rails on with the panel's vddio, before the panel's reset */

static struct hakios_spmi arbiter;
static uint16_t channel_of[16][256];         /* per slave and peripheral: the channel that reaches it, +1 */
static bool arbiter_mapped;

/* the arbiter mapped and the channel of every peripheral found (once); false when the arbiter is not known */
static bool
pmic_snoop_map(void)
{
	if (!arbiter_mapped) {
		if (!hakios_spmi_map(&arbiter)) {
			say("nvt: pmic snoop: the arbiter is of a version this kernel does not know\n");
			return false;
		}
		arbiter_mapped = true;
		memset(channel_of, 0, sizeof(channel_of));
	}
	for (uint32_t n = 0; n < arbiter.channels && n < 1024; n++) {
		uint32_t id = SPMI_ID_OF(hakios_spmi_channel_map(&arbiter, n));
		unsigned slave = id >> 8, pid = id & 0xff;

		if (id != 0 && slave < 16 && (channel_of[slave][pid] == 0 || hakios_spmi_channel_owner(&arbiter, n) == arbiter.system)) {
			channel_of[slave][pid] = (uint16_t)(n + 1);
		}
	}
	return true;
}

/* `count' registers of one peripheral of one slave (1 to 8), read through its channel */
static bool
pmic_read(uint8_t slave, uint8_t pid, uint8_t reg, uint8_t *values, unsigned count)
{
	const char *problem;

	if (channel_of[slave][pid] == 0) {
		return false;
	}
	hakios_spmi_lock();
	problem = hakios_spmi_read(hakios_spmi_observer(&arbiter, channel_of[slave][pid] - 1), reg, values, count);
	hakios_spmi_unlock();
	return problem == NULL;
}

static void
pmic_snoop_say(void)
{
	uint8_t first[10], rest[64];
	const char *problem;
	unsigned said = 0, absent = 0;

	if (!pmic_snoop_map()) {
		return;
	}
	for (unsigned slave = 0; slave < 16; slave++) {
		for (unsigned pid = 0; pid < 256; pid++) {
			vm_offset_t channel;

			if (channel_of[slave][pid] == 0) {
				continue;
			}
			channel = hakios_spmi_observer(&arbiter, channel_of[slave][pid] - 1);
			hakios_spmi_lock();
			problem = hakios_spmi_read(channel, 0x04, first, 2);
			hakios_spmi_unlock();
			if (problem != NULL || first[0] == 0) {
				absent++;
				continue;
			}
			hakios_spmi_lock();
			problem = hakios_spmi_read(channel, 0x40, rest, 8);
			for (unsigned n = 8; problem == NULL && n < 64; n += 8) {
				problem = hakios_spmi_read(channel, (uint8_t)(0x40 + n), rest + n, 8);
			}
			hakios_spmi_unlock();
			if (problem != NULL) {
				say("nvt: pmic: slave %u peripheral %02x: type %02x.%02x, then %s at 0x%02x\n", slave, pid, first[0], first[1],
				    problem, 0x40 + 8 * (unsigned)(rest[0] == 0xEE));
				continue;
			}
			{
				char text[4 * 64 + 1];
				unsigned n = 0;

				for (unsigned i = 0; i < 64; i++) {
					n += (unsigned)snprintf(text + n, sizeof text - n, "%s%02x", i != 0 ? " " : "", rest[i]);
				}
				say("nvt: pmic: slave %u peripheral %02x: type %02x.%02x %s\n", slave, pid, first[0], first[1], text);
			}
			said++;
		}
	}
	say("nvt: pmic snoop: %u peripherals said, %u not there or not readable (%u channels, system %u)\n", said, absent,
	    arbiter.channels, arbiter.system);
}
#endif /* HAKIOS_MMIO_TEST */

/* which pins, and where on the bus: the board's touch-i2c { } */
#define WIRED                   (&hakios_board()->touch_i2c)
#define PIN_SDA                 ((unsigned)WIRED->sda)
#define PIN_SCL                 ((unsigned)WIRED->scl)
#define PIN_INT                 ((unsigned)WIRED->interrupt)
#define PIN_RESET               ((unsigned)WIRED->reset)        /* low = in reset */
#define HW_ADDRESS              ((uint8_t)WIRED->address)       /* the device tree's address: the one the reset command takes */

/* a pin as it is, in words (as board/imu.c says its pins) */
static void
show_pin(unsigned pin, const char *what)
{
	uint32_t cfg = rd(GPIO_CFG(pin)), io = rd(GPIO_IO(pin));

	say("nvt: gpio%u (%s): function %u, pull %u, %u mA, %s, reads %u (cfg %08x, io %08x)\n", pin, what, (cfg >> 2) & 15, cfg & 3,
	    (((cfg >> 6) & 7) + 1) * 2, (cfg & CFG_OUTPUT) ? (io & 2 ? "drives high" : "drives low") : "input", io & 1, cfg, io);
}

/* step 1, at a look too: reads of the pin controller only */
static void
show_pins(void)
{
	say("nvt: step 1: the pins as they were found\n");
	show_pin(PIN_SDA, "I2C data");
	show_pin(PIN_SCL, "I2C clock");
	show_pin(PIN_INT, "interrupt");
	show_pin(PIN_RESET, "reset");
}

/* ---- the supplies (RPMh), as board/ft5x06.c has them --------------------------------------------------------------
 * Regulators the firmware's resource manager switches on a vote, found by their names in the command database the boot
 * loader left (board/cmd_db.h), asked through this system's slot set (board/rpmh.h). The board's touch-i2c { } names
 * them (io_supply, analog_supply, analog_millivolts); without names nothing is switched. */

#define CMD_DB_PHYS             (hakios_board()->rpmh.cmd_db)           /* the SoC file's rpmh { } */
#define CMD_DB_SIZE             (hakios_board()->rpmh.cmd_db_size)
#define RSC_PHYS                (hakios_board()->rpmh.rsc)      /* the application processor's "DRV 2" */
#define RSC_SIZE                0x10000UL

/* On the way out every wait spins: interrupts are off and the other cores stopped (as in board/ft5x06.c). */
static void __attribute__((unused))    /* (not where a test stands in for board/rpmh.h) */
nvt_wait_us(uint32_t us)
{
	if (__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		spin_us(us);
	} else {
		sleep_us(us);
	}
}

#define sleep_us nvt_wait_us
#include "rpmh.h"                    /* a slot set's registers, and one request through it */
#undef sleep_us

#define VRM_VOLTAGE             0               /* a regulator's registers, from its address: millivolts */
#define VRM_ENABLE              4
#define VRM_MODE                8
#define VRM_MODE_LDO_HPM        7
#define IO_MILLIVOLTS           1800            /* the I/O supply: the bus's level */
#define SUPPLY_SETTLE_MS        10
#define SUPPLIED                (WIRED->io_supply != NULL || WIRED->analog_supply != NULL)

#include "cmd_db.h"

static vm_offset_t rsc, cmd_db;       /* the slot set and the database, mapped once the board names a supply */

/* each supply's RPMh address once it has been asked for, whether the request went through or not; 0: not asked */
static uint32_t io_supply_at, analog_supply_at;

/* The RPMh address of a regulator by its name in the command database the boot loader left; 0 = none. */
static uint32_t
rpmh_address(const char *name)
{
	const struct cmd_db_header *db = (const struct cmd_db_header *)cmd_db;

	if (db == NULL || rsc == 0) {
		say("nvt: RPMh or its command database is not mapped\n");
		return 0;
	}
	if (!hakios_cmd_db_valid(db)) {
		say("nvt: no command database (magic %02x %02x %02x %02x)\n", db->magic[0], db->magic[1], db->magic[2],
		    db->magic[3]);
		return 0;
	}
	return hakios_cmd_db_address(db, CMD_DB_SIZE, name);
}

/* (without the lock on the way out: the other cores are stopped, one of them perhaps holding it -- as board/ft5x06.c) */
static bool
rpmh_write(const uint32_t *address, const uint32_t *data, unsigned count)
{
	bool locking = !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST);
	const char *problem;

	if (locking) {
		hakios_rpmh_lock();
	}
	problem = hakios_rpmh_send_rsc(rsc, hakios_board()->rpmh.tcs_offset, address, data, count);
	if (locking) {
		hakios_rpmh_unlock();
	}
	if (problem != NULL) {
		say("nvt: RPMh: %s\n", problem);
	}
	return problem == NULL;
}

static bool
supply_on(const char *name, uint32_t millivolts, uint32_t *asked)
{
	uint32_t base = rpmh_address(name);
	uint32_t address[3] = { base + VRM_VOLTAGE, base + VRM_ENABLE, base + VRM_MODE };
	uint32_t data[3] = { millivolts, 1, VRM_MODE_LDO_HPM };

	if (base == 0 || (base >> 16 & 0xf) != 4) {
		say("nvt: no RPMh regulator %s (address 0x%x)\n", name, base);
		return false;
	}
	say("nvt: regulator %s at 0x%x: %u mV, on\n", name, base, millivolts);
	*asked = base;
	return rpmh_write(address, data, 3);
}

/* this driver's vote for a supply withdrawn, if it voted (only the enable: another may want the regulator on) */
static void
supply_off(const char *name, uint32_t *asked)
{
	uint32_t address = *asked + VRM_ENABLE, off = 0;

	if (*asked == 0) {
		return;
	}
	*asked = 0;
	say("nvt: regulator %s: vote withdrawn\n", name);
	(void)rpmh_write(&address, &off, 1);
}

/* ---- I2C by hand (as in board/ft5x06.c) ------------------------------------------------------------------- */

#include "i2c_gpio.h"                /* the two lines, a bit, a byte, the bus taken and given back */

static struct i2c_gpio i2c_bus;          /* (its two pins: the board's, at the start) */
static const char not_at_rest[] = "the I2C bus is not at rest", not_acknowledged[] = "nobody acknowledged";
static const char *failed = not_acknowledged;   /* why the last transfer did not go through: one of the two */
static unsigned refusals_said;

/* The bus's two pins as the run's first transaction found them, which is what every transaction and the run's end give back. */
static uint32_t bus_found_cfg[2], bus_found_io[2];
static bool bus_found;

static void
bus_record(void)
{
	if (__atomic_load_n(&bus_found, __ATOMIC_SEQ_CST)) {
		return;
	}
	bus_found_cfg[0] = rd(GPIO_CFG(i2c_bus.sda));
	bus_found_cfg[1] = rd(GPIO_CFG(i2c_bus.scl));
	bus_found_io[0] = rd(GPIO_IO(i2c_bus.sda));
	bus_found_io[1] = rd(GPIO_IO(i2c_bus.scl));
	__atomic_store_n(&bus_found, true, __ATOMIC_SEQ_CST);
}

static void
bus_give_back(void)
{
	for (unsigned i = 0; i < 2; i++) {
		i2c_bus.found_cfg[i] = bus_found_cfg[i];
		i2c_bus.found_io[i] = bus_found_io[i];
	}
	i2c_gpio_give_back(&i2c_bus);
	__atomic_store_n(&on_bus, false, __ATOMIC_SEQ_CST);
}

static bool
bus_take(void)
{
	bus_record();
	/* (on the bus before the pins are touched: a thread stopped inside the take leaves them to the run's end to give back) */
	__atomic_store_n(&on_bus, true, __ATOMIC_SEQ_CST);
	if (i2c_gpio_take(&i2c_bus)) {
		return true;
	}
	bus_give_back();
	if (refusals_said++ < 4) {
		say("nvt: the I2C bus is not at rest (gpio%u reads %u, gpio%u reads %u): not touched\n", PIN_SDA,
		    i2c_gpio_level(PIN_SDA), PIN_SCL, i2c_gpio_level(PIN_SCL));
	}
	failed = not_at_rest;
	return false;
}

/* `count' bytes written to the chip at `addr' (its page, or its reset command) */
static bool
write_at(uint8_t addr, const uint8_t *bytes, unsigned count)
{
	bool answered;

	if (!bus_take()) {
		return false;
	}
	i2c_gpio_start(&i2c_bus);
	answered = i2c_gpio_write(&i2c_bus, (uint8_t)(addr << 1));
	for (unsigned i = 0; answered && i < count; i++) {
		answered = i2c_gpio_write(&i2c_bus, bytes[i]);
	}
	i2c_gpio_stop(&i2c_bus);
	bus_give_back();
	if (!answered) {
		failed = not_acknowledged;
	}
	return answered;
}

/* `count' bytes read from index `reg' on, from the chip at `addr' (it counts the index up across the read); `acks', when
 * given, tells which of the three first bytes were acknowledged (1: the address, 2: the register, 4: the address to read) */
static bool
read_at(uint8_t addr, uint8_t reg, uint8_t *values, unsigned count, unsigned *acks)
{
	bool answered;

	if (acks != NULL) {
		*acks = 0;
	}
	if (!bus_take()) {
		return false;
	}
	i2c_gpio_start(&i2c_bus);
	answered = i2c_gpio_write(&i2c_bus, (uint8_t)(addr << 1));
	if (answered && acks != NULL) {
		*acks |= 1;
	}
	answered = answered && i2c_gpio_write(&i2c_bus, reg);
	if (answered && acks != NULL) {
		*acks |= 2;
	}
	if (answered) {
		i2c_gpio_start(&i2c_bus);
		answered = i2c_gpio_write(&i2c_bus, (uint8_t)(addr << 1 | 1));
		if (answered && acks != NULL) {
			*acks |= 4;
		}
	}
	for (unsigned i = 0; i < count; i++) {
		values[i] = answered ? i2c_gpio_read(&i2c_bus, i + 1 < count) : 0xff;
	}
	i2c_gpio_stop(&i2c_bus);
	bus_give_back();
	if (!answered) {
		failed = not_acknowledged;
	}
	return answered;
}

static uint8_t data_address;          /* which of the chip's addresses answers the reads: the firmware's, or the board's */

static bool
regs_read(uint8_t reg, uint8_t *values, unsigned count)
{
	return read_at(data_address, reg, values, count, NULL);
}

/* the page the next index is on: 0xFF, the address's bits 23:16, 15:8 (board/nvt_report.h) */
static bool
page_set(uint32_t page)
{
	const uint8_t bytes[3] = { 0xff, (uint8_t)(page >> 16), (uint8_t)(page >> 8) };

	return write_at(data_address, bytes, 3);
}

/* ---- touches ------------------------------------------------------------------------------------------- */

static uint32_t flip, trace;
static uint32_t panel_x, panel_y;       /* the largest coordinates: the board's, or the chip's own if it says others */
static struct { bool down; uint32_t x, y; } contact[NVT_CONTACTS];
static uint16_t down_mask;              /* a bit for each finger that is down, by its slot */
static unsigned contacts;               /* how many fingers the board's chip reports */
static struct {
	uint32_t looks, reports, idle, bad, reads_failed, positions, whole, finger_frames, frames_said;
	uint32_t ups, timed_ups;           /* records that said a finger up; fingers nvt_lift_ms said up */
	uint32_t line_rise, line_vain;     /* reads begun at the line's rise; after a wait for it that ran out */
	uint32_t line_latched, absences;   /* of the rises: seen by the latch alone; fingers lifted by a report without them */
	uint32_t traces;                   /* the looks said (the trace) */
	uint32_t irq_arrived, irq_foreign, irq_woke;   /* the line's interrupt: come, of another pin's, the waits it ended at an edge */
	uint64_t read_us, wait_us;         /* spent reading the chip; waiting for its line (asleep since nvt_wait=1) */
} seen;
static uint32_t lift_ms;                  /* nvt_lift_ms=N: a finger down with no report with a finger in it for N ms is said up (0: never) */
static uint32_t bus_khz;                  /* nvt_i2c_khz=N: the reports read by the hand's fast way at that clock (0: the slow way, 100 kHz) */
static uint64_t last_finger_us;           /* when a report last had a finger in it */
static bool gesture, silent_said;         /* a finger went down and none has gone up since; its silent while said once */
static uint8_t trace_due;                 /* the looks are to be said, and why (TRACE_...) */

/*
 * A report into touches, as the mainline port's driver reports a frame: a record says its finger landed, moves or lifted; a
 * finger the report does not have is lifted with it -- mainline's slots are made with INPUT_MT_DROP_UNUSED, by which a frame's
 * sync lifts every slot the frame did not report, and the stock driver's reader answers the mask of the fingers its frame has
 * (nvt_get_touch_points(): the others are lifted by the framework). The chip names every finger it sees in every frame: a
 * finger held still is told of at its frame rate, by UPDATE records (runs 97 and 98 of 2026-12-06). (Until 2026-12-05 a finger
 * the report did not have was lifted too, then from 2026-12-05 it stayed down until a record of its own said it lifted: run
 * 60 had a still finger lifted a quarter second on -- by a reader of the first bytes of a frame, at 13 bytes a look.)
 * A finger a record says landed that is down already moves.
 */
static void
report(const struct nvt_frame *frame, unsigned slots)
{
	for (unsigned id = 0; id < slots && id < contacts; id++) {
		if (frame->event[id] == 0 && contact[id].down) {
			hakios_touch_post(HAKIOS_TOUCH_UP, id, contact[id].x, contact[id].y);
			contact[id].down = false;
			down_mask &= (uint16_t)~(1u << id);
			seen.ups++;
			seen.absences++;
		}
	}
	for (unsigned id = 0; id < slots && id < contacts; id++) {
		uint32_t x, y;

		if (frame->event[id] == 0) {
			continue;
		}
		if (frame->event[id] == NVT_EVENT_UP) {
			if (contact[id].down) {
				hakios_touch_post(HAKIOS_TOUCH_UP, id, contact[id].x, contact[id].y);
				contact[id].down = false;
				down_mask &= (uint16_t)~(1u << id);
				seen.ups++;
				if (down_mask == 0 && gesture && trace_due == 0) {
					trace_due = TRACE_UP;        /* the gesture's end: the looks around it are said */
				}
			}
			continue;
		}
		x = (uint32_t)frame->x[id] * 65535 / panel_x;
		y = (uint32_t)frame->y[id] * 65535 / panel_y;
		if (flip & 1) {
			x = 65535 - x;
		}
		if (flip & 2) {
			y = 65535 - y;
		}
		if (!contact[id].down) {
			if (trace && seen.positions < 40) {
				say("nvt: finger %u down at %u, %u (of %u x %u); the line reads %s\n", id, frame->x[id], frame->y[id], panel_x,
				    panel_y, gpio_get(PIN_INT) ? "high" : "low");
			}
			if (down_mask == 0) {
				gesture = true;              /* a gesture begins: its end is what the trace is for */
				silent_said = false;
			}
			hakios_touch_post(HAKIOS_TOUCH_DOWN, id, x, y);
			contact[id].down = true;
			down_mask |= (uint16_t)(1u << id);
		} else if (contact[id].x != x || contact[id].y != y) {
			hakios_touch_post(HAKIOS_TOUCH_MOVE, id, x, y);
		}
		contact[id].x = x;
		contact[id].y = y;
		seen.positions++;
	}
}

/* every finger that is down, lifted: when the chip can no longer be asked (its bus fails, it is reset, the run ends) */
static void
release(void)
{
	if (down_mask != 0 && gesture && trace_due == 0) {
		trace_due = TRACE_RELEASED;
	}
	for (unsigned id = 0; id < contacts && id < NVT_CONTACTS; id++) {
		if (contact[id].down) {
			hakios_touch_post(HAKIOS_TOUCH_UP, id, contact[id].x, contact[id].y);
			contact[id].down = false;
		}
	}
	down_mask = 0;
}

/* ---- the chip: its reset, its firmware's information ------------------------------------------------------------------ */

/*
 * The interrupt's detector (as board/goodix.c has it from Linux pinctrl-msm.c: enable 0, polarity 1, detection [3:2], raw status 4;
 * the status's bit 0, written 0 to clear). Mainline's card takes the chip's line as a rising edge (msm_gpio_irq_set_type():
 * detection 1 with the polarity), and with the raw status on the detector latches that edge into its status whether or not the
 * interrupt is enabled -- an edge narrower than a look at the line every 20 us would catch, or one that came while a read had
 * the thread (run 98 of 2026-12-06: the bus at 400 kHz, a report read in 2.3 ms, and after a swipe's last record the line never
 * read high again while the buffer was all ones: no record saying a finger up in 432 reports). nvt_latch=1: from step 5 on the
 * edges are latched and routed nowhere (the enable is cleared), and a latched edge is to this driver what the line high is
 * (line_pending()). The detector is as it was found at the run's end.
 */
#define GPIO_INTR_CFG(n)        (tlmm + 0x1000UL * (n) + 8)
#define GPIO_INTR_STATUS(n)     (tlmm + 0x1000UL * (n) + 0xc)
#define INTR_ENABLE             (1u << 0)
#define INTR_POLARITY           (1u << 1)
#define INTR_DETECTION(v)       ((uint32_t)(v) << 2)    /* 1 with POLARITY: the rising edge; 2 with it: the falling edge */
#define INTR_DETECTION_MASK     (3u << 2)
#define INTR_RAW_STATUS_EN      (1u << 4)

static bool latch_asked, latch_armed; /* nvt_latch=1; the detector set, and to be put back */
static uint32_t intr_cfg_found;

/*
 * The pin controller's one interrupt to the GIC (2026-12-17): every pin whose detector is enabled raises it, level high
 * (Linux's msm_gpio_irq_handler() looks at each enabled pin's status) -- the tlmm node's "interrupts = <0 208 4>" in the
 * stock's device tree as in the mainline port's. Whose a pin's is, is its detector's [10:8]: intr_target_kpss_val, 3 on
 * cliffs (pinctrl-cliffs.c). A driver takes it as board/bt_wcn6750.c takes its own: level, masked in the handler, let in
 * only while the thread waits.
 */
#define TLMM_SUMMARY_SPI        208
#define INTR_TARGET(v)          ((uint32_t)(v) << 8)
#define INTR_TARGET_MASK        (7u << 8)

static void
line_latch_arm(void)
{
	uint32_t cfg;

	if (!latch_asked) {
		return;
	}
	cfg = rd(GPIO_INTR_CFG(PIN_INT));
	wr(GPIO_INTR_CFG(PIN_INT), (cfg & ~(INTR_ENABLE | INTR_DETECTION_MASK | INTR_POLARITY)) | INTR_DETECTION(1) | INTR_POLARITY |
	    INTR_RAW_STATUS_EN);
	wr(GPIO_INTR_STATUS(PIN_INT), 0);
	if (!latch_armed) {
		intr_cfg_found = cfg;
		latch_armed = true;
	}
	say("nvt: the interrupt's detector was 0x%x, is 0x%x: the rising edges of the chip's line are latched from here on, routed "
	    "nowhere (nvt_latch=1)\n", cfg, rd(GPIO_INTR_CFG(PIN_INT)));
}

/* Whether the chip has a report waiting: its line high now, or its rising edge latched since the last look (cleared then).
 * Looked at only: nothing cleared (line_sleep() peeks between its sleeps; the look that reads clears, in poll_once()). */
static bool
line_up(void)
{
	return gpio_get(PIN_INT) || (latch_armed && (rd(GPIO_INTR_STATUS(PIN_INT)) & 1) != 0);
}

static bool
line_pending(bool *latched)
{
	if (gpio_get(PIN_INT)) {
		return true;
	}
	if (!latch_armed || !(rd(GPIO_INTR_STATUS(PIN_INT)) & 1)) {
		return false;
	}
	wr(GPIO_INTR_STATUS(PIN_INT), 0);
	*latched = true;
	seen.line_latched++;
	return true;
}

/* The pins bring-up configures, as it found them: what the run's end configures them back to. */
static unsigned pin_number[2];
static uint32_t pin_found_cfg[2], pin_found_io[2];
static bool configured;                 /* bring-up has begun to change things: there is something to put back */

static void
pins_record(void)
{
	pin_number[0] = PIN_RESET;
	pin_number[1] = PIN_INT;
	for (unsigned i = 0; i < 2; i++) {
		pin_found_cfg[i] = rd(GPIO_CFG(pin_number[i]));
		pin_found_io[i] = rd(GPIO_IO(pin_number[i]));
	}
	__atomic_store_n(&configured, true, __ATOMIC_SEQ_CST);
}

/* the pins this driver configured back as they were found (this file's head): bounded, and without sleeping on the way out */
static void
pins_back(void)
{
	if (!__atomic_load_n(&configured, __ATOMIC_SEQ_CST)) {
		return;                         /* (nothing was changed, or it has been put back already) */
	}
	if (WIRED->analog_supply != NULL) {
		supply_off(WIRED->analog_supply, &analog_supply_at);
	}
	if (WIRED->io_supply != NULL) {
		supply_off(WIRED->io_supply, &io_supply_at);
	}
	for (unsigned i = 0; i < 2; i++) {
		wr(GPIO_IO(pin_number[i]), pin_found_io[i] & 2);        /* the level first, as gpio_output() */
		wr(GPIO_CFG(pin_number[i]), pin_found_cfg[i]);
	}
	if (latch_armed) {
		wr(GPIO_INTR_STATUS(PIN_INT), 0);
		wr(GPIO_INTR_CFG(PIN_INT), intr_cfg_found);
		latch_armed = false;
	}
	__atomic_store_n(&configured, false, __ATOMIC_SEQ_CST);
	say("nvt: the pins as found\n");
}

/* The reset held low and let go (this file's head: Timings). */
static void
reset_pulse(void)
{
	gpio_set(PIN_RESET, false);
	wait_ms(RESET_LOW_MS);
	gpio_set(PIN_RESET, true);
}

/*
 * The chip asked its reset state, `tries` times RESET_STATE_GAP_MS apart, until it says it is past its IC reset (0xA1
 * on). True if so; said either way.
 */
static bool
reset_state_wait(const char *after, unsigned tries)
{
	uint8_t state = 0, seen = 0;
	bool acknowledged = false;

	for (unsigned attempt = 0; attempt < tries && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST); attempt++) {
		wait_ms(RESET_STATE_GAP_MS);
		acknowledged = regs_read(NVT_REG_RESET_STATE, &state, 1);
		if (!acknowledged || state < NVT_RESET_REK || state > NVT_RESET_MAX) {
			continue;
		}
		seen = state;
		if (!nvt_reset_state_ready(state)) {
			continue;                /* 0xa1: the baseline is being made; a report read now is 0xff's: waited for */
		}
		say("nvt: reset state 0x%02x after %s (%u ms)%s\n", state, after, (attempt + 1) * RESET_STATE_GAP_MS,
		    attempt >= RESET_STATE_TRIES ? ", after the baseline's making" : "");
		return true;
	}
	if (seen != 0) {
		say("nvt: reset state 0x%02x after %s: the baseline still being made %u ms on\n", seen, after, tries * RESET_STATE_GAP_MS);
		return true;
	}
	say("nvt: no reset state after %s: %s\n", after, acknowledged ? "the chip answers, but not with one" : failed);
	return false;
}

/* Novatek's reset command: 0x00 0x69 to the hardware address, then its 35 ms */
static bool
reset_command(void)
{
	static const uint8_t command[2] = { 0x00, 0x69 };

	if (!write_at(HW_ADDRESS, command, 2)) {
		say("nvt: the reset command to 0x%02x: %s\n", HW_ADDRESS, failed);
		return false;
	}
	wait_ms(AFTER_COMMAND_MS);
	return true;
}

/*
 * The address the chip reads at: its firmware's (Novatek's own for the family), else the one the board's device tree
 * has for it -- where that is another than the family's hardware address. 0x62 is the reset command's, not a place to
 * read a register: what is read there comes back 0xAA (the Alldocube U880's, 2026-12-05, after the reset command), and
 * an answer there is no event buffer. (Until 2026-12-05 both were tried for the tablet, whose device tree says 0x62:
 * the host test's model has a second device answer there with zeros, and a chip coming up between the two probes of
 * a look -- twice in thirty runs of that test -- was taken for one reading at 0x62, and brought up no more for it.) The
 * event buffer's
 * first bytes are read once, whole, into `data'. 0 when nobody answers; nothing said.
 */
static unsigned address_acks[2];      /* what acknowledged in address_probe()'s last look: 1 its address, 2 the register, 4 the address to read */

static uint8_t
address_probe(uint8_t *data)
{
	static const uint8_t candidates[2] = { NVT_FIRMWARE_ADDRESS, 0 };     /* (the second: the board's) */

	for (unsigned i = 0; i < 2; i++) {
		uint8_t addr = candidates[i] ? candidates[i] : HW_ADDRESS;
		bool same = i == 1 && (HW_ADDRESS == NVT_FIRMWARE_ADDRESS || HW_ADDRESS == NVT_HARDWARE_ADDRESS);

		address_acks[i] = 0;
		if (same || !read_at(addr, NVT_REG_EVENT, data, NVT_PROBE_BYTES, &address_acks[i])) {
			continue;
		}
		return addr;
	}
	return 0;
}

/* of the two addresses, what the last look saw acknowledge (for the log) */
static const char *
acks_said(char *text, size_t size)
{
	static const uint8_t candidates[2] = { NVT_FIRMWARE_ADDRESS, 0 };

	text[0] = '\0';
	for (unsigned i = 0; i < 2; i++) {
		uint8_t addr = candidates[i] ? candidates[i] : HW_ADDRESS;

		if (address_acks[i] == 0 || (i == 1 && (HW_ADDRESS == NVT_FIRMWARE_ADDRESS || HW_ADDRESS == NVT_HARDWARE_ADDRESS))) {
			continue;
		}
		snprintf(text + strlen(text), size - strlen(text), "%s0x%02x acknowledges its %s", text[0] ? ", " : "", addr,
		    address_acks[i] & 2 ? (address_acks[i] & 4 ? "address, the register and the read" : "address and the register") : "address only");
	}
	return text;
}

/* what address_probe() found, said; `how' tells of the address ("", or after how long it answered) */
static void
address_said(const char *when, uint8_t address, const char *how, const uint8_t *data)
{
	say("nvt: %s: the chip answers at 0x%02x%s: the event buffer's first bytes %02x %02x %02x %02x %02x %02x %02x\n", when, address,
	    how, data[0], data[1], data[2], data[3], data[4], data[5], data[6]);
	if (address != NVT_FIRMWARE_ADDRESS) {
		say("nvt: the chip does not answer at its firmware address 0x%02x, but at the board's 0x%02x: read there\n",
		    NVT_FIRMWARE_ADDRESS, HW_ADDRESS);
	}
}

/* the address, or addresses, the chip is asked at for its registers (address_probe()), as the log says them */
static const char *
asked_at(void)
{
	static char text[40];

	if (HW_ADDRESS == NVT_FIRMWARE_ADDRESS || HW_ADDRESS == NVT_HARDWARE_ADDRESS) {
		snprintf(text, sizeof text, "0x%02x", NVT_FIRMWARE_ADDRESS);
	} else {
		snprintf(text, sizeof text, "0x%02x nor at 0x%02x", NVT_FIRMWARE_ADDRESS, HW_ADDRESS);
	}
	return text;
}

/* Once, as the chip was left (a look) */
static uint8_t
address_found(const char *when)
{
	uint8_t data[NVT_PROBE_BYTES];
	uint8_t address = address_probe(data);

	if (address == 0) {
		say("nvt: %s: nobody answers at %s: %s\n", when, asked_at(), failed);
		return 0;
	}
	address_said(when, address, "", data);
	return address;
}

/*
 * The chip's address after a reset, asked for as long as its reset state is waited for (RESET_STATE_TRIES tries,
 * RESET_STATE_GAP_MS apart): a chip boots its firmware from its flash after its reset and answers from some tens of
 * milliseconds on -- not at once. The U880's, asked once at the first millisecond, did not answer, and was taken for
 * absent (2026-12-03). Said once, with how long it took.
 */
static uint8_t
address_wait(const char *after, uint32_t ms)
{
	uint8_t data[NVT_PROBE_BYTES];
	uint64_t began = now_us();
	uint8_t address = 0;

	while (address == 0 && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST) && (uint32_t)((now_us() - began) / 1000) < ms) {
		address = address_probe(data);
		if (address != 0) {
			break;
		}
		wait_ms(RESET_STATE_GAP_MS);
	}
	if (address == 0) {
		char acks[160];

		acks_said(acks, sizeof acks);
		if (acks[0] != '\0') {
			say("nvt: after %s: nobody answers the event buffer for %u ms, but %s\n", after, (unsigned)((now_us() - began) / 1000), acks);
		} else {
			say("nvt: after %s: nobody answers at %s for %u ms: %s\n", after, asked_at(),
			    (unsigned)((now_us() - began) / 1000), failed);
		}
		return 0;
	}
	char how[40];

	snprintf(how, sizeof how, " after %u ms", (unsigned)((now_us() - began) / 1000));
	address_said(after, address, how, data);
	return address;
}

static uint32_t int_at_power = 1;       /* nvt_int=N: the interrupt's line while the chip comes up (below) */

/*
 * nvt_int=N: how the interrupt's line is kept while the chip comes up, and after every look at it that changes it:
 *   0  an input pulled down -- as Android's kernel finds the pad on the Alldocube U880 (the boot chain leaves it so; the
 *      driver's pinctrl group with the pull-up is never applied there)
 *   1  an input pulled up (the default here)
 *   2  driven low
 *   3  driven high
 */
static void
int_rest(void)
{
	switch (int_at_power) {
	case 0:
		gpio_configure(PIN_INT, 0, PULL_DOWN, 2, false);
		break;
	case 2:
		gpio_output(PIN_INT, false, PULL_NONE, 2);
		break;
	case 3:
		gpio_output(PIN_INT, true, PULL_NONE, 2);
		break;
	default:
		gpio_configure(PIN_INT, 0, PULL_UP, 2, false);
		break;
	}
}

/*
 * The interrupt's line, pulled neither way, as the chip leaves it: said with when. A chip that runs drives its line
 * (high, between its pulses); one without power leaves it to wherever it drifts -- so this tells the two apart
 * where nobody answers (the Alldocube U880's, 2026-12-03).
 */
static void
line_said(const char *when)
{
	unsigned level;

	gpio_configure(PIN_INT, 0, PULL_NONE, 2, false);
	spin_us(100);
	level = gpio_get(PIN_INT);
	int_rest();
	say("nvt: the interrupt's line, pulled neither way, reads %u %s\n", level, when);
}

/* How fast the data line rises, said: where nobody answers, a line that rises too slowly for the bus's speed is one reason.
 * With the pin's own pull-up, then with no pull at all: whether anything outside pulls the line up, and how fast */
static void
rise_said(void)
{
	unsigned rise, bare, at;
	static const unsigned delays[] = { 1, 2, 2, 5, 10, 20, 80, 100, 200 };

	if (!bus_take()) {
		return;
	}
	rise = i2c_gpio_rise(&i2c_bus);
	i2c_gpio_line(i2c_bus.sda, false);
	spin_us(5);
	wr(GPIO_CFG(i2c_bus.sda), 0);
	for (bare = 0, at = 0; at < 9; at++) {
		spin_us(delays[at]);
		bare |= (unsigned)i2c_gpio_level(i2c_bus.sda) << at;
	}
	i2c_gpio_line(i2c_bus.sda, true);
	bus_give_back();
	say("nvt: the data line let go reads %u %u %u %u %u %u at 1, 3, 5, 10, 20, 40 us\n", rise & 1, (rise >> 1) & 1,
	    (rise >> 2) & 1, (rise >> 3) & 1, (rise >> 4) & 1, (rise >> 5) & 1);
	say("nvt: ... and with no pull of the pin's own %u %u %u %u %u %u %u %u %u at 1, 3, 5, 10, 20, 40, 120, 220, 420 us\n",
	    bare & 1, (bare >> 1) & 1, (bare >> 2) & 1, (bare >> 3) & 1, (bare >> 4) & 1, (bare >> 5) & 1, (bare >> 6) & 1,
	    (bare >> 7) & 1, (bare >> 8) & 1);
}

/* one address byte, and nothing else: whether the device at `address' acknowledges it */
#ifndef HAKIOS_MMIO_TEST
static bool
bare_ask(uint8_t address)
{
	bool acknowledged;

	if (!bus_take()) {
		return false;
	}
	i2c_gpio_start(&i2c_bus);
	acknowledged = i2c_gpio_write(&i2c_bus, (uint8_t)(address << 1));
	i2c_gpio_stop(&i2c_bus);
	bus_give_back();
	return acknowledged;
}

static void
bytes_said(const char *what, const uint8_t *bytes, unsigned count)
{
	char text[160];
	unsigned n = 0;

	for (unsigned i = 0; i < count && n < sizeof text; i++) {
		n += (unsigned)snprintf(text + n, sizeof text - n, "%s%02x", i != 0 ? " " : "", bytes[i]);
	}
	say("nvt: explore: %s: %s\n", what, text);
}

#endif /* HAKIOS_MMIO_TEST */

/*
 * nvt_scan=2 (TEMPORARY, with the snoop): with the rails on (L16 at Android's 3008 mV: its registers say 0x0bc0), the bus
 * taken once and kept open drain throughout, as a serial engine keeps it: when the chip's two addresses begin to answer
 * a bare address byte, polled every fifth of a second after its reset; every second every address of the bus; how long
 * the clock is held; then what it says at its boot loader's, and after the writes Novatek's own probe makes there.
 *
 * nvt_scan=3: the same, with the chip's four lines driven low before its rails come on (half a second before): the boot
 * loader leaves the bus's two lines as outputs driving high, and with the chip's rails off whatever reaches its pins
 * through their protection diodes powers it ghostly -- for a minute here, for the second or two of Android's boot there.
 */
#ifndef HAKIOS_MMIO_TEST
static bool
bit_here(bool out, unsigned *held)
{
	bool in;

	i2c_gpio_line(i2c_bus.sda, out);
	i2c_gpio_half_bit();
	i2c_gpio_line(i2c_bus.scl, true);
	for (*held = 0; !i2c_gpio_level(i2c_bus.scl) && *held < i2c_gpio_stretch_most; (*held)++) {
		i2c_gpio_half_bit();
	}
	if (*held > i2c_gpio_stretched) {
		i2c_gpio_stretched = *held;
	}
	i2c_gpio_half_bit();
	in = i2c_gpio_level(i2c_bus.sda);
	i2c_gpio_line(i2c_bus.scl, false);
	return in;
}

/* the bus held: one address byte, and nothing else; `held': how many half bits the clock was held low over it */
static bool
ask_held(uint8_t address, unsigned *held)
{
	bool answered = true, high = i2c_gpio_level(i2c_bus.sda) && i2c_gpio_level(i2c_bus.scl);
	unsigned one;

	for (*held = 0; high; high = false) {
		i2c_gpio_start(&i2c_bus);
		for (int bit = 7; bit >= 0 && answered; bit--) {
			answered = bit_here(((unsigned)address >> bit) & 1, &one);
			*held += one;
		}
		if (answered) {
			answered = !bit_here(true, &one);
			*held += one;
		}
		i2c_gpio_stop(&i2c_bus);
		return answered;
	}
	*held = 0;
	return false;
}

/*
 * The interrupt's pin read with the pin's own pull-up while the chip is held in reset (a chip that has power leaves the line
 * alone there; one without it takes the pull-up's current into its supply pin), and the data line driven low, let go with
 * no pull of the pin's own and read as it rises -- a bit for each of 1, 3, 5, 10, 20, 40, 120, 220 and 420 microseconds
 * (whether anything outside the SoC pulls the line up); the line then as the boot loader left it. Said after `text'.
 */
static void
rise_said_bare(const char *text)
{
	static const unsigned delays[] = { 1, 2, 2, 5, 10, 20, 80, 100, 200 };
	char line[200];
	unsigned seen = 0;

	gpio_configure(PIN_INT, 0, PULL_UP, 2, false);
	spin_us(200);
	(void)snprintf(line, sizeof line, text, gpio_get(PIN_INT));
	gpio_output(PIN_SDA, false, PULL_NONE, 2);
	spin_us(5);
	gpio_configure(PIN_SDA, 0, PULL_NONE, 2, false);
	for (unsigned at = 0; at < 9; at++) {
		spin_us(delays[at]);
		seen |= (unsigned)gpio_get(PIN_SDA) << at;
	}
	gpio_output(PIN_SDA, true, PULL_UP, 2);
	say("%sthe data line let go with no pull reads %u %u %u %u %u %u %u %u %u at 1, 3, 5, 10, 20, 40, 120, 220, 420 us\n",
	    line, seen & 1, (seen >> 1) & 1, (seen >> 2) & 1, (seen >> 3) & 1, (seen >> 4) & 1, (seen >> 5) & 1, (seen >> 6) & 1,
	    (seen >> 7) & 1, (seen >> 8) & 1);
}

/* (nvt_scan=8 and 9, below: the pads, the others' blocks, the resets and the power orders) */
static void reset_asked(void);
static void chain_pins_asked(void);
static void lines_drained(void);
static void line_times_said(const char *after);
static void asked_said(const char *what, uint32_t ms);
static void low_reset_asked(void);
static void power_order_asked(void);

static void
explore(void)
{
#ifndef HAKIOS_MMIO_TEST
	static const uint8_t page[3] = { 0xff, 0x00, 0x69 }, command[2] = { 0x00, 0x69 };
	const uint8_t addresses[2] = { HW_ADDRESS, NVT_FIRMWARE_ADDRESS };
	uint8_t data[NVT_PROBE_BYTES], values[8];
	uint64_t began;
	unsigned acks, held, longest = 0, not_high = 0, answers[2] = { 0, 0 }, first_ms[2] = { 0, 0 }, ticks = 0, scans = 0;
	unsigned scan_answers = 0, asked = 0, level;
	bool mapped = pmic_snoop_map(), got;

	/* what the chip's lines say of it before anything is switched: its interrupt pulled up while it is held in reset (a chip
	 * that has power leaves the line alone there; one without it takes the pull-up's current into its supply pin), and
	 * whether the bus's line rises with no pull of the pin's own (pull-ups outside the SoC) */
	gpio_output(PIN_RESET, false, PULL_NONE, 8);
	rise_said_bare("nvt: explore: before anything is switched: the interrupt, pulled up, reads %u; ");
	if (scan_asked == 7) {
		/* the rails as found: said, not asked */
		if (mapped) {
			uint8_t rail[8];

			if (pmic_read(1, 0xcb, 0x40, rail, 8)) {
				say("nvt: explore: as found, L11: %02x %02x %02x %02x %02x %02x %02x %02x\n", rail[0], rail[1], rail[2], rail[3],
				    rail[4], rail[5], rail[6], rail[7]);
			}
			if (pmic_read(1, 0xd0, 0x40, rail, 8)) {
				say("nvt: explore: as found, L16: %02x %02x %02x %02x %02x %02x %02x %02x\n", rail[0], rail[1], rail[2], rail[3],
				    rail[4], rail[5], rail[6], rail[7]);
			}
			if (pmic_read(4, 0xa1, 0x40, rail, 8)) {
				say("nvt: explore: as found, smpe3: %02x %02x %02x %02x %02x %02x %02x %02x\n", rail[0], rail[1], rail[2], rail[3],
				    rail[4], rail[5], rail[6], rail[7]);
			}
		}
	} else if (scan_asked >= 4 && scan_asked <= 6) {
		/* what else Android has on and this kernel found off (2026-12-03): the PMR735A's third SMPS, through the resource
		 * manager (the two enabled blocks of the PM7550BA are not this system's to write: the arbiter faults) */
		if (rpmh_address("smpe3") != 0) {
			(void)supply_on("smpe3", 2208, &asked);
			wait_ms(10);
			if (pmic_read(4, 0xa1, 0x40, values, 8)) {
				say("nvt: explore: smpe3: %02x %02x %02x %02x %02x %02x %02x %02x\n", values[0], values[1], values[2], values[3],
				    values[4], values[5], values[6], values[7]);
			}
		} else {
			say("nvt: explore: no resource smpe3\n");
		}
	}
	if (scan_asked == 3) {
		/* the rails off again (the votes step 2 made withdrawn), and seen off; the four lines low meanwhile */
		if (WIRED->analog_supply != NULL) {
			supply_off(WIRED->analog_supply, &analog_supply_at);
		}
		if (WIRED->io_supply != NULL) {
			supply_off(WIRED->io_supply, &io_supply_at);
		}
		gpio_output(PIN_SDA, false, PULL_NONE, 2);
		gpio_output(PIN_SCL, false, PULL_NONE, 2);
		gpio_output(PIN_INT, false, PULL_NONE, 2);
		gpio_output(PIN_RESET, false, PULL_NONE, 8);
		wait_ms(500);
		if (mapped) {
			uint8_t rail[8];

			if (pmic_read(1, 0xcb, 0x40, rail, 8) && pmic_read(1, 0xd0, 0x46, rail + 2, 1)) {
				say("nvt: explore: the four lines low for half a second; L11 0x46 = %02x, L16 0x46 = %02x\n", rail[6], rail[2]);
			}
		}
	}
	/* the rails as Android has them (the resource manager writes the millivolts asked, less four: 3012 makes 0x0bc0) */
	if (scan_asked == 7) {
		/* as found */
	} else if (scan_asked >= 3 && WIRED->io_supply != NULL) {
		(void)supply_on(WIRED->io_supply, IO_MILLIVOLTS, &io_supply_at);
	}
	if (scan_asked != 7 && WIRED->analog_supply != NULL && supply_on(WIRED->analog_supply, 3012, &analog_supply_at)) {
		wait_ms(10);
		if (mapped && pmic_read(1, 0xd0, 0x40, values, 4)) {
			say("nvt: explore: L16: registers %02x %02x %02x %02x\n", values[0], values[1], values[2], values[3]);
		}
	}
	if (mapped && pmic_read(1, 0xcb, 0x40, values, 4)) {
		say("nvt: explore: L11: registers %02x %02x %02x %02x\n", values[0], values[1], values[2], values[3]);
	}
	if (scan_asked == 3) {
		/* the lines as the boot loader left them, which is what the bus's first take is to find */
		gpio_output(PIN_SDA, true, PULL_UP, 2);
		gpio_output(PIN_SCL, true, PULL_UP, 2);
		gpio_output(PIN_RESET, false, PULL_NONE, 8);
	}
	rise_said_bare("nvt: explore: with the rails on, in reset: the interrupt, pulled up, reads %u; ");
	line_said("with the rails on, before any reset");
	if (scan_asked >= 8) {
		reset_asked();
	}
	if (scan_asked == 9) {
		chain_pins_asked();
	}
	if (scan_asked == 9) {
		low_reset_asked();
		power_order_asked();
	}
	wait_ms(scan_asked == 4 ? 2000 : 500);
	if (scan_asked == 6) {
		/* the bus connector's third pad (Goodix's MISO on the other variant of this board; no driver of Android's names it):
		 * its state, whether anything pulls or clamps it, and the chip asked with it driven each way */
		const unsigned pad = 18;

		gpio_configure(pad, 0, PULL_NONE, 2, false);
		show_pin(pad, "the connector's third pad");
		gpio_configure(pad, 0, PULL_UP, 2, false);
		spin_us(200);
		level = gpio_get(pad);
		gpio_configure(pad, 0, PULL_DOWN, 2, false);
		spin_us(200);
		say("nvt: explore: pad %u reads %u with a pull-up, %u with a pull-down\n", pad, level, gpio_get(pad));
		gpio_configure(pad, 0, PULL_NONE, 2, false);
		for (unsigned i = 0; i < 2 && answers[0] == 0; i++) {
			gpio_output(pad, i != 0, PULL_NONE, 8);
			wait_ms(100);
			reset_pulse();
			wait_ms(100);
			for (unsigned n = 0; n < 16 && answers[0] == 0 && answers[1] == 0; n++) {
				if (bare_ask(HW_ADDRESS)) {
					answers[0]++;
				}
				if (bare_ask(NVT_FIRMWARE_ADDRESS)) {
					answers[1]++;
				}
				wait_ms(250);
			}
			say("nvt: explore: the pad driven %s, the chip reset: 0x%02x answered %u times, 0x%02x %u\n", i != 0 ? "low" : "high",
			    HW_ADDRESS, answers[0], NVT_FIRMWARE_ADDRESS, answers[1]);
		}
		gpio_configure(pad, 0, PULL_NONE, 2, false);
		if (answers[0] != 0 || answers[1] != 0) {
			goto asked;
		}
		reset_pulse();
		wait_ms(100);
	}
	reset_pulse();
	wait_ms(100);
	if (!bus_take()) {
		return;
	}
	began = now_us();
	while (!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST) && (uint32_t)((now_us() - began) / 1000) < 20000) {
		for (unsigned i = 0; i < 2; i++) {
			if (ask_held(addresses[i], &held)) {
				if (answers[i]++ == 0) {
					first_ms[i] = (unsigned)((now_us() - began) / 1000);
					say("nvt: explore: the first answer at 0x%02x, after %u ms, the line %u\n", addresses[i], first_ms[i],
					    i2c_gpio_level(PIN_INT));
				}
			}
			if (held > longest) {
				longest = held;
			}
		}
		if (++ticks % 5 == 0) {
			scans++;
			for (uint8_t a = 0x08; a < 0x78; a++) {
				if (ask_held(a, &held) && ++scan_answers <= 8) {
					say("nvt: explore: scan %u: 0x%02x answers, after %u ms\n", scans, a, (unsigned)((now_us() - began) / 1000));
				}
			}
		}
		if (answers[0] >= 3 && answers[1] >= 3) {
			break;
		}
		if (!i2c_gpio_level(i2c_bus.sda) || !i2c_gpio_level(i2c_bus.scl)) {
			not_high++;
		}
		wait_ms(200);
	}
	if (!i2c_gpio_level(i2c_bus.sda) || !i2c_gpio_level(i2c_bus.scl)) {
		not_high++;
	}
	bus_give_back();
	say("nvt: explore: in %u ms 0x%02x answered %u times (first after %u ms), 0x%02x %u times (first after %u ms); the clock "
	    "held at most %u half bits; the lines not both high before asking %u times; %u scans, %u answers\n",
	    (unsigned)((now_us() - began) / 1000), addresses[0], answers[0], first_ms[0], addresses[1], answers[1], first_ms[1],
	    longest, not_high, scans, scan_answers);
asked:
	acks = 0;
	got = read_at(HW_ADDRESS, NVT_REG_EVENT, data, sizeof data, &acks);
	say("nvt: explore: the event buffer read at 0x62: %s (acknowledged 0x%x)\n", got ? "read" : failed, acks);
	bytes_said("its bytes", data, sizeof data);
	got = write_at(HW_ADDRESS, page, 3) && write_at(HW_ADDRESS, command, 2);
	say("nvt: explore: the boot loader's reset (page 0x69, 0x00 0x69 to 0x62): %s\n", got ? "taken" : failed);
	wait_ms(AFTER_COMMAND_MS);
	line_said("after it");
	say("nvt: explore: after it 0x%02x %s, 0x%02x %s\n", HW_ADDRESS, bare_ask(HW_ADDRESS) ? "answers" : "is silent",
	    NVT_FIRMWARE_ADDRESS, bare_ask(NVT_FIRMWARE_ADDRESS) ? "answers" : "is silent");
	acks = 0;
	got = read_at(NVT_FIRMWARE_ADDRESS, NVT_REG_EVENT, data, sizeof data, &acks);
	say("nvt: explore: the event buffer read at 0x01: %s (acknowledged 0x%x)\n", got ? "read" : failed, acks);
	bytes_said("its bytes", data, sizeof data);
	acks = 0;
	got = read_at(NVT_FIRMWARE_ADDRESS, NVT_REG_RESET_STATE, data, 6, &acks);
	say("nvt: explore: the reset state read at 0x01: %s (acknowledged 0x%x)\n", got ? "read" : failed, acks);
	bytes_said("its bytes", data, 6);
#endif
}


/*
 * nvt_scan=8 (TEMPORARY): the pads themselves, read back. Every earlier look took the pin controller's word for what
 * it drove and what it read: a pad whose output never reaches the chip -- another line's number, a rail behind it --
 * looks exactly like a chip that is not there. Each of the four lines is read as the run found it, as an input with no
 * pull, pulled up and pulled down, and driven low and high; the two rails' registers are said with them, once as the
 * kernel found them and once after this driver's votes; and the chip is asked with its reset line held low (what this
 * driver takes for "in reset"), floating, pulled up and high.
 */

/* a pad's level with its configuration `cfg' (as found) under another pull, as an input or driven at `high' */
static unsigned
pad_level(unsigned pin, unsigned cfg, unsigned pull, bool driven, bool high, uint32_t after_us)
{
	unsigned level;

	wr(GPIO_IO(pin), high ? 2 : 0);
	wr(GPIO_CFG(pin), (cfg & ~(3u | CFG_OUTPUT)) | pull | (driven ? CFG_OUTPUT : 0));
	spin_us(after_us);
	level = gpio_get(pin);
	return level;
}

/*
 * The four pads as found, then driven low, let go with no pull (30 us and 1 ms after), pulled up, pulled down, driven
 * high, each time as found again (a line a pad). A line let go from low that reads high has pull-ups outside the SoC,
 * powered; one that stays low has none (or a chip without power holding it).
 */
static void
pads_said(const char *when)
{
	static const char * const what[4] = { "I2C data", "I2C clock", "interrupt", "reset" };
	const unsigned pins[4] = { PIN_SDA, PIN_SCL, PIN_INT, PIN_RESET };
	unsigned found[4][2], levels[4][7];

	bus_record();
	found[0][0] = bus_found_cfg[0];
	found[0][1] = bus_found_io[0];
	found[1][0] = bus_found_cfg[1];
	found[1][1] = bus_found_io[1];
	found[2][0] = pin_found_cfg[0];
	found[2][1] = pin_found_io[0];
	found[3][0] = pin_found_cfg[1];
	found[3][1] = pin_found_io[1];
	for (unsigned i = 0; i < 4; i++) {
		unsigned pin = pins[i], cfg = found[i][0];

		wr(GPIO_IO(pin), found[i][1] & 2);
		wr(GPIO_CFG(pin), cfg);
		spin_us(200);
		levels[i][0] = gpio_get(pin);
		levels[i][1] = pad_level(pin, cfg, PULL_NONE, true, false, 30);
		levels[i][2] = pad_level(pin, cfg, PULL_NONE, false, false, 30);
		levels[i][3] = pad_level(pin, cfg, PULL_NONE, false, false, 1000);
		levels[i][4] = pad_level(pin, cfg, PULL_UP, false, false, 30);
		levels[i][5] = pad_level(pin, cfg, PULL_DOWN, false, false, 30);
		levels[i][6] = pad_level(pin, cfg, PULL_NONE, true, true, 30);
		wr(GPIO_IO(pin), found[i][1] & 2);
		wr(GPIO_CFG(pin), cfg);
	}
	spin_us(200);
	say("nvt: the pads %s -- each pad: as found, reads; driven low; let go, reads after 30 us and after 1 ms; pulled up; "
	    "pulled down; driven high\n", when);
	for (unsigned i = 0; i < 4; i++) {
		say("nvt:   gpio%u (%s): %u; %u; %u %u; %u; %u; %u\n", pins[i], what[i], levels[i][0], levels[i][1], levels[i][2],
		    levels[i][3], levels[i][4], levels[i][5], levels[i][6]);
	}
}

/* the two rails' registers 0x40 to 0x47 (L11, L16: slave 1's 0xcb and 0xd0), and the enables of the three blocks Android
 * has on with them (the PM7550BA's 0x3d and 0x4f, the PM8010's 0x24), said */
static void
rails_said(const char *when)
{
	uint8_t r[8];

	if (!pmic_snoop_map()) {
		return;
	}
	{
		static const struct { uint8_t slave, pid; const char *what; } blocks[3] = {
			{ 7, 0x3d, "the PM7550BA's 0x3d" }, { 7, 0x4f, "the PM7550BA's 0x4f" }, { 0xc, 0x24, "the PM8010's 0x24" },
		};
		char line[200];
		unsigned n = 0;

		for (unsigned b = 0; b < 3; b++) {
			uint8_t enable = 0xff;

			(void)pmic_read(blocks[b].slave, blocks[b].pid, 0x46, &enable, 1);
			n += (unsigned)snprintf(line + n, sizeof line - n, "%s%s %02x", b != 0 ? ", " : "", blocks[b].what, enable);
		}
		say("nvt: rails %s: %s\n", when, line);
	}
	if (pmic_read(1, 0xcb, 0x40, r, 8)) {
		say("nvt: rails %s: L11 %02x %02x %02x %02x %02x %02x %02x %02x\n", when, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
	}
	if (pmic_read(1, 0xd0, 0x40, r, 8)) {
		say("nvt: rails %s: L16 %02x %02x %02x %02x %02x %02x %02x %02x\n", when, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
	}
}

/* both addresses asked every fifth of a second for `ms': how many times each answered (the caller holds the bus) */
static void
held_asked(const char *what, uint32_t ms)
{
	uint64_t began = now_us();
	unsigned held, answers[2] = { 0, 0 };

	while (!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST) && (uint32_t)((now_us() - began) / 1000) < ms) {
		if (ask_held(HW_ADDRESS, &held)) {
			answers[0]++;
		}
		if (ask_held(NVT_FIRMWARE_ADDRESS, &held)) {
			answers[1]++;
		}
		if (answers[0] >= 3 && answers[1] >= 3) {
			break;
		}
		wait_ms(200);
	}
	say("nvt: %s: 0x%02x answered %u times, 0x%02x %u times (%u ms)\n", what, HW_ADDRESS, answers[0], NVT_FIRMWARE_ADDRESS,
	    answers[1], ms);
}

static void
asked_said(const char *what, uint32_t ms)
{
	if (!bus_take()) {
		say("nvt: %s: the bus is not at rest\n", what);
		return;
	}
	held_asked(what, ms);
	bus_give_back();
}

static uint32_t stretch_most = 100;     /* nvt_stretch=N: how long, in half bits, the chip may hold the clock (i2c_gpio.h) */
/*
 * (the Alldocube U880, 2026-12-05.) Android's own way with the chip, frame for frame, each frame taking the bus for itself
 * as this driver's frames do (nvt_scan=30: nothing of the panel is touched).
 *
 * In Android the stock driver lets the chip's reset go itself and speaks to it 10 ms after, the interrupt's line an
 * output low: every frame is taken, at every boot. In hakios the same was never answered -- in runs 23, 24, 27, 28 and 29
 * -- and in every one of those each frame took the bus for itself from pins the chain left driving high; with the bus
 * held from before the reset's release on (the lines open-drain throughout) the chip took the word at once (runs 22, 26,
 * 30). The difference was in i2c_gpio.h's i2c_gpio_line(): written the one way round, the value 0 reached a pad that
 * still drove high, and each transaction began with a low glitch on each line, a start and a stop that no transaction
 * made. Written the other way round now. So here the reset let go after having been driven low since step 2, the line
 * an output low; the word to 0x62 from the first millisecond on, each said, until it is taken; and then Android's
 * driver's probe with its own waits, the mainline port's frames, and its way in after five failures.
 */
static void
woken_asked(void)
{
				static const uint8_t index_reset[2] = { 0x00, 0x69 }, page_a5[2] = { 0x00, 0xa5 }, page_35[2] = { 0x00, 0x35 };
				static const uint8_t id_page[3] = { 0x34, 0x01, 0xff }, id_index[7] = { 0x40, 0, 0, 0, 0, 0, 0 };
				static const uint8_t boot_page[3] = { 0xff, 0x34, 0x01 }, boot_reset[2] = { 0x60, 0x00 };
				static const uint8_t event_page[3] = { 0xff, 0x02, 0xfd };
				static const uint16_t again[7] = { 40, 60, 100, 200, 500, 1000, 2000 };
				uint8_t values[13];
				uint32_t acks, heard = 0, asked = 0, now_ms;
				uint64_t let_go;
				bool taken;
				unsigned round;

				gpio_output(PIN_INT, false, PULL_NONE, 2);        /* as Android's probe has it: an output, low */
				wait_ms(2);
				gpio_output(PIN_RESET, true, PULL_NONE, 8);        /* driven low since step 2: let go */
				let_go = now_us();
				say("nvt: the chip's reset let go (driven low since step 2; the interrupt's line an output low), under a panel left as the "
								"boot loader has it, each frame taking the bus for itself (the lines released before their value is written): 00 69 to "
								"0x%02x from the first millisecond until it is taken, or 30 ms, each said; the clock waited for up to %u half bits a bit "
								"(nvt_stretch=%u)\n", HW_ADDRESS, i2c_gpio_stretch_most, stretch_most);

#define LEAVING() (__atomic_load_n(&leaving, __ATOMIC_SEQ_CST))
#define WRITE(addr, bytes, text) do { \
				bool taken_; \
				if (LEAVING()) { \
								break; \
				} \
				i2c_gpio_stretched = 0; \
				taken_ = write_at(addr, bytes, sizeof bytes); \
				asked++; heard += taken_; \
				say("nvt: %s: %s to 0x%02x: %s (the clock held at most %u half bits)\n", text, #bytes, addr, taken_ ? "taken" : failed, \
								i2c_gpio_stretched); \
} while (0)
#define READ(addr, reg, count, text) do { \
				bool taken_; \
				if (LEAVING()) { \
								break; \
				} \
				memset(values, 0, sizeof values); \
				i2c_gpio_stretched = 0; \
				taken_ = read_at(addr, reg, values, count, &acks); \
				asked++; heard += taken_; \
				if (taken_) { \
								say("nvt: %s: %u read at 0x%02x from 0x%02x: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x " \
												"(acknowledged 0x%x; the clock held at most %u half bits)\n", text, (unsigned)(count), addr, reg, values[0], \
												values[1], values[2], values[3], values[4], values[5], values[6], values[7], values[8], values[9], values[10], \
												values[11], values[12], acks, i2c_gpio_stretched); \
				} else { \
								say("nvt: %s: %u read at 0x%02x from 0x%02x: %s (acknowledged 0x%x; the clock held at most %u half bits)\n", text, \
												(unsigned)(count), addr, reg, failed, acks, i2c_gpio_stretched); \
				} \
} while (0)

				for (round = 1; !LEAVING() && now_us() - let_go < 30000 && heard == 0; round++) {
								i2c_gpio_stretched = 0;
								taken = write_at(HW_ADDRESS, index_reset, sizeof index_reset);
								asked++;
								heard += taken;
								now_ms = (unsigned)(now_us() - let_go);
								if (round <= 12 || taken || round % 10 == 0) {
												say("nvt:   %u us, word %u: 00 69 to 0x%02x: %s (the clock held at most %u half bits)\n", now_ms, round, HW_ADDRESS,
																taken ? "taken" : failed, i2c_gpio_stretched);
								}
				}
				for (unsigned g = 0; heard == 0 && g < sizeof again / sizeof again[0] && !LEAVING(); g++) {
								char text[48];

								now_ms = (unsigned)((now_us() - let_go) / 1000);
								if (now_ms < again[g]) {
												wait_ms(again[g] - now_ms);
								}
								snprintf(text, sizeof text, "%u ms after the reset", again[g]);
								WRITE(HW_ADDRESS, index_reset, text);
				}
				if (heard == 0) {
								goto out;
				}
				/* Android's driver's probe (nvt_get_fw_info), as its binary has it, with its waits */
				wait_ms(35);
				WRITE(HW_ADDRESS, page_a5, "the stock's probe, 35 ms on");
				wait_ms(15);
				WRITE(HW_ADDRESS, page_35, "the stock's probe, 15 ms on");
				wait_ms(10);
				WRITE(NVT_FIRMWARE_ADDRESS, id_page, "the stock's probe, 10 ms on");
				WRITE(NVT_FIRMWARE_ADDRESS, id_index, "the stock's probe");
				READ(NVT_FIRMWARE_ADDRESS, 0x40, 7, "the stock's probe: the chip's id");
				WRITE(HW_ADDRESS, id_page, "the stock's frames at 0x62");
				WRITE(HW_ADDRESS, id_index, "the stock's frames at 0x62");
				READ(HW_ADDRESS, 0x40, 7, "the stock's frames at 0x62");
				/* the mainline port's: the event page, the reset state, the event buffer */
				WRITE(NVT_FIRMWARE_ADDRESS, event_page, "the port's event page");
				READ(NVT_FIRMWARE_ADDRESS, 0x60, 1, "the port's reset state");
				READ(NVT_FIRMWARE_ADDRESS, 0x00, 13, "the port's event buffer");
				WRITE(HW_ADDRESS, index_reset, "00 69 again, 35 ms, the buffer at 0x62");
				wait_ms(35);
				READ(HW_ADDRESS, 0x00, 13, "00 69 again, 35 ms, the buffer at 0x62");
				/* Android's driver's way in after its five failures: the boot loader's reset; then its probe and the port's again */
				WRITE(NVT_FIRMWARE_ADDRESS, boot_page, "the stock's way in");
				WRITE(NVT_FIRMWARE_ADDRESS, boot_reset, "the stock's way in");
				WRITE(HW_ADDRESS, index_reset, "the stock's way in");
				wait_ms(35);
				WRITE(NVT_FIRMWARE_ADDRESS, id_page, "after the way in");
				WRITE(NVT_FIRMWARE_ADDRESS, id_index, "after the way in");
				READ(NVT_FIRMWARE_ADDRESS, 0x40, 7, "after the way in: the chip's id");
				WRITE(NVT_FIRMWARE_ADDRESS, event_page, "after the way in: the port's event page");
				READ(NVT_FIRMWARE_ADDRESS, 0x60, 1, "after the way in: the port's reset state");
				READ(NVT_FIRMWARE_ADDRESS, 0x00, 13, "after the way in: the port's event buffer");
out:
#undef LEAVING
#undef WRITE
#undef READ
				gpio_configure(PIN_INT, 0, PULL_NONE, 2, false);
				spin_us(100);
				say("nvt: %u words and frames, %u answered; the interrupt's line, pulled neither way, %u at the end\n", asked, heard,
								gpio_get(PIN_INT));
}

/*
 * nvt_scan=9, the rest of it: the chip's reset released with the bus's two lines held low (a state no way in has
 * tried), and its rails the other way round -- the analog one first, then the I/O's -- after two seconds off, with
 * the four lines low meanwhile (nothing reaches the chip through them as it comes on).
 */
static void
low_reset_asked(void)
{
	if (!bus_take()) {
		say("nvt: the reset with the bus low: the bus is not at rest\n");
		return;
	}
	i2c_gpio_line(i2c_bus.sda, false);
	i2c_gpio_line(i2c_bus.scl, false);
	gpio_output(PIN_RESET, false, PULL_NONE, 8);
	wait_ms(100);
	gpio_set(PIN_RESET, true);
	wait_ms(100);
	i2c_gpio_line(i2c_bus.sda, true);
	i2c_gpio_line(i2c_bus.scl, true);
	held_asked("the reset released with the bus's two lines held low until 100 ms after, the chip asked", 3000);
	bus_give_back();
}

static void
power_order_asked(void)
{
	uint8_t r[8];

	if (!bus_take()) {
		say("nvt: the rails the other way round: the bus is not at rest: nothing is done\n");
		return;
	}
	i2c_gpio_line(i2c_bus.sda, false);
	i2c_gpio_line(i2c_bus.scl, false);
	gpio_output(PIN_INT, false, PULL_NONE, 2);
	gpio_output(PIN_RESET, false, PULL_NONE, 8);
	supply_off(WIRED->analog_supply, &analog_supply_at);
	supply_off(WIRED->io_supply, &io_supply_at);
	wait_ms(2000);
	if (pmic_snoop_map() && pmic_read(1, 0xcb, 0x40, r, 8) && pmic_read(1, 0xd0, 0x46, r + 6, 1)) {
		say("nvt: the rails the other way round: two seconds off: L11 0x46 = %02x, L16 0x46 = %02x\n", r[6], r[2]);
	}
	(void)supply_on(WIRED->analog_supply, WIRED->analog_mv, &analog_supply_at);
	wait_ms(20);
	(void)supply_on(WIRED->io_supply, IO_MILLIVOLTS, &io_supply_at);
	wait_ms(20);
	gpio_set(PIN_RESET, true);
	wait_ms(20);
	i2c_gpio_line(i2c_bus.sda, true);
	i2c_gpio_line(i2c_bus.scl, true);
	gpio_configure(PIN_INT, 0, PULL_UP, 2, false);
	held_asked("the analog rail first, the I/O's 20 ms later, the reset released 20 ms after that, the chip asked", 5000);
	bus_give_back();
}

/*
 * nvt_scan=10 (TEMPORARY): the chip's four lines driven low for nvt_drain_ms, and nothing else -- no supply asked for,
 * no byte on the bus. What keeps the chip alive through Mu-Silicium's switching L11 and L16 off (its state has stayed
 * through that, and through warm reboots) is taken to be its pins: pull-ups on an always-on rail, the current going in
 * through the pins' protection diodes. With the lines low that stops, and whatever domain of the chip lived on it is
 * without power for that long. Said after: where the lines stand once let go.
 */
static void
lines_drained(void)
{
	unsigned data, clock, reset, intr;

	gpio_output(PIN_SDA, false, PULL_NONE, 2);
	gpio_output(PIN_SCL, false, PULL_NONE, 2);
	gpio_output(PIN_INT, false, PULL_NONE, 2);
	gpio_output(PIN_RESET, false, PULL_NONE, 8);
	say("nvt: the chip's four lines driven low for %u ms, no supply asked for (nvt_scan=10)\n", drain_ms);
	wait_ms(drain_ms);
	gpio_configure(PIN_SDA, 0, PULL_NONE, 2, false);
	gpio_configure(PIN_SCL, 0, PULL_NONE, 2, false);
	gpio_configure(PIN_INT, 0, PULL_NONE, 2, false);
	gpio_configure(PIN_RESET, 0, PULL_NONE, 8, false);
	spin_us(50);
	data = gpio_get(PIN_SDA);
	clock = gpio_get(PIN_SCL);
	intr = gpio_get(PIN_INT);
	reset = gpio_get(PIN_RESET);
	say("nvt: let go after that, 50 us on, with no pull of the pins' own: the data line %u, the clock %u, the interrupt %u, "
	    "the reset %u\n", data, clock, intr, reset);
	pins_back();
}

/*
 * nvt_scan=9 (TEMPORARY): the pins Android's kernel finds driven with no owner of Linux's -- set by its boot chain
 * and left (its /sys/kernel/debug/gpio of 2026-12-03): gpio132 out high, 10 mA, no pull; gpio82 out high, pulled
 * up; gpio88, 89 and 90 out low, no pull; gpio15 out low, pulled down; gpio6 out low. Each as Android has it, a
 * group at a time, the chip asked after each; then every way of its reset with them all as Android's; then as found.
 * (What was tried here first, the PM7550BA's 0x3d and 0x4f written as Android has them, was an SError: they are the
 * charger's, the always-on processor's to write.)
 */
static void
chain_pins_asked(void)
{
	static const struct { unsigned pin, ma, pull; bool high; } as_android[] = {
		{ 132, 10, PULL_NONE, true }, { 82, 2, PULL_UP, true }, { 88, 2, PULL_NONE, false }, { 89, 2, PULL_NONE, false },
		{ 90, 2, PULL_NONE, false }, { 15, 2, PULL_DOWN, false }, { 6, 2, PULL_DOWN, false },
	};
	static const struct { unsigned first, count; const char *what; } groups[] = {
		{ 0, 1, "gpio132 high, the chip reset, asked" }, { 1, 1, "gpio82 high too, the chip reset, asked" },
		{ 2, 3, "gpio88, 89 and 90 low too, the chip reset, asked" }, { 5, 2, "gpio15 and 6 low too, the chip reset, asked" },
	};
	uint32_t found_cfg[7], found_io[7];

	for (unsigned i = 0; i < 7; i++) {
		found_cfg[i] = rd(GPIO_CFG(as_android[i].pin));
		found_io[i] = rd(GPIO_IO(as_android[i].pin));
		show_pin(as_android[i].pin, "one of the boot chain's");
	}
	for (unsigned g = 0; g < sizeof groups / sizeof groups[0]; g++) {
		for (unsigned i = groups[g].first; i < groups[g].first + groups[g].count; i++) {
			gpio_output(as_android[i].pin, as_android[i].high, as_android[i].pull, as_android[i].ma);
		}
		gpio_output(PIN_RESET, false, PULL_NONE, 8);
		wait_ms(100);
		gpio_set(PIN_RESET, true);
		wait_ms(20);
		asked_said(groups[g].what, 2000);
	}
	gpio_output(PIN_RESET, false, PULL_NONE, 8);
	wait_ms(100);
	gpio_set(PIN_RESET, true);
	line_said("with the boot chain's pins as Android has them, 100 ms after the reset");
	reset_asked();
	for (unsigned i = 0; i < 7; i++) {
		wr(GPIO_IO(as_android[i].pin), found_io[i] & 2);
		wr(GPIO_CFG(as_android[i].pin), found_cfg[i]);
	}
	say("nvt: the boot chain's pins as found\n");
}

/*
 * The interrupt's line pulled neither way, at 10, 100 and 1000 ms after the reset line went high: a chip that runs
 * its firmware drives its line; one that does not leaves it wherever the last pull left it.
 */
static void
line_times_said(const char *after)
{
	static const uint32_t gaps_ms[] = { 10, 90, 900 };
	unsigned levels[3];

	gpio_configure(PIN_INT, 0, PULL_NONE, 2, false);
	for (unsigned i = 0; i < 3; i++) {
		wait_ms(gaps_ms[i]);
		levels[i] = gpio_get(PIN_INT);
	}
	gpio_configure(PIN_INT, 0, PULL_UP, 2, false);
	say("nvt: the interrupt's line, pulled neither way, reads %u, %u, %u at 10, 100 and 1000 ms %s\n", levels[0], levels[1],
	    levels[2], after);
}

/* the chip asked with its reset line low, floating, pulled up, high, and after a long reset pulse */
static void
reset_asked(void)
{
	unsigned floating;

	gpio_output(PIN_RESET, false, PULL_NONE, 8);
	wait_ms(100);
	asked_said("the reset line held low, the chip asked", 1000);
	gpio_configure(PIN_RESET, 0, PULL_NONE, 8, false);
	spin_us(1000);
	floating = gpio_get(PIN_RESET);
	asked_said("the reset line floating, the chip asked", 1000);
	gpio_configure(PIN_RESET, 0, PULL_UP, 8, false);
	spin_us(1000);
	say("nvt: the reset line reads %u floating, %u with a pull-up (an input)\n", floating, gpio_get(PIN_RESET));
	asked_said("the reset line pulled up, the chip asked", 1000);
	gpio_output(PIN_RESET, true, PULL_NONE, 8);
	line_times_said("after the reset line went high");
	line_said("after the reset line went high, 1 s in");
	asked_said("the reset line high, the chip asked", 3000);
	gpio_set(PIN_RESET, false);
	wait_ms(100);
	gpio_set(PIN_RESET, true);
	line_times_said("after a reset pulse of 100 ms");
	asked_said("after a reset pulse of 100 ms, the chip asked", 3000);
}

/* nvt_scan=1: which addresses from 0x08 to 0x77 acknowledge a bare address byte, said once nobody has (TEMPORARY, with the
 * snoop) */
static void
scan_said(void)
{
	char found[224];
	unsigned n = 0;

	found[0] = '\0';
	if (!bus_take()) {
		return;
	}
	for (uint8_t a = 0x08; a < 0x78; a++) {
		bool acknowledged;

		i2c_gpio_start(&i2c_bus);
		acknowledged = i2c_gpio_write(&i2c_bus, (uint8_t)(a << 1));
		i2c_gpio_stop(&i2c_bus);
		if (acknowledged) {
			n += (unsigned)snprintf(found + n, sizeof found - n, " %02x", a);
		}
	}
	bus_give_back();
	say("nvt: scan of the bus:%s%s\n", n != 0 ? " answer" : " nothing answers, 0x08 to 0x77", found);
}
#endif /* HAKIOS_MMIO_TEST */

/* A reset made with the interrupt's line driven through it: how Novatek's chips are told to come up in their boot loader, where the
 * firmware is downloaded to (the line held low, or high: which of the two a chip wants is said by none of their documents here). The
 * line stays driven until line_freed(): a chip may look at it long after its reset */
static void
reset_with_line(bool high)
{
	gpio_output(PIN_INT, high, PULL_NONE, 2);
	wait_ms(2);
	gpio_set(PIN_RESET, false);
	wait_ms(RESET_LOW_MS);
	gpio_set(PIN_RESET, true);
}

static void
line_freed(void)
{
	int_rest();
}

/*
 * Step 4: the firmware's information, on the event buffer's page -- which is found by trying the pages of the chips
 * whose memory map Novatek's driver has (nvt_report.h) until the information reads whole -- and the project id. The
 * chip's page is the event buffer's after. False when no page has it (said): the chip is then read as it was after
 * its reset, whose page Novatek's driver trusts.
 */
static uint32_t event_page;              /* the page the reports are read on: 0 until identify() found it */

static bool
identify(void)
{
	static const uint32_t pages[NVT_EVENT_PAGE_COUNT] = NVT_EVENT_PAGES;
	uint8_t info[NVT_FW_INFO_BYTES + 1], id[3];      /* (the page's, from 0x78: eleven bytes, and one more for the look) */
	struct nvt_fw_info fw;

	for (unsigned i = 0; i < NVT_EVENT_PAGE_COUNT && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST); i++) {
		if (!page_set(pages[i]) || !regs_read(NVT_REG_FW_INFO, info, sizeof(info))) {
			say("nvt: the page 0x%x: %s\n", pages[i], failed);
			return false;
		}
		if (!nvt_fw_info_whole(info)) {
			if (i == 0) {
				/* said once, for the chip whose layout is not this driver's yet */
				say("nvt: the page 0x%x: 0x%02x on reads %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x: not the "
				    "firmware's information as this driver reads it\n", pages[i], NVT_REG_FW_INFO, info[0], info[1], info[2],
				    info[3], info[4], info[5], info[6], info[7], info[8], info[9], info[10], info[11]);
			}
			continue;
		}
		fw = nvt_fw_info_decode(info);
		say("nvt: the firmware's information, on the event buffer's page 0x%x: version %u, x_num %u, y_num %u, %u x %u, %u buttons, "
		    "%u touch points\n", pages[i], fw.version, fw.x_num, fw.y_num, fw.width, fw.height, fw.buttons, fw.points);
		if (fw.points != 0 && fw.points != contacts) {
			/* (the Alldocube U880's says 10, and the board's ten fingers are that) */
			say("nvt: the board says %u fingers: the firmware's %u touch points are what is read\n", contacts, fw.points);
			contacts = fw.points > NVT_CONTACTS ? NVT_CONTACTS : fw.points;
		}
		if (regs_read(NVT_REG_PROJECT_ID, id, sizeof(id))) {
			/* (the two bytes from 0x9a on, the first the high one: Novatek's (buf[2] << 8) + buf[1]) */
			say("nvt: the project id 0x%02x%02x\n", id[1], id[0]);
		}
		/*
		 * The chip's size, one less: the largest coordinate a report holds. (The mainline port's driver, of the same bytes:
		 * width - 1; the stock module's input device: 1599 and 2559. The Alldocube U880's chip says 1600 x 2560 and its
		 * board file 1599 x 2559: the same, run 37 of 2026-12-05.) Where the two differ, the chip's are what its reports
		 * are scaled by; a size no report could hold (its coordinates are 12 bits) is not taken.
		 */
		uint32_t largest_x = (uint32_t)fw.width - 1, largest_y = (uint32_t)fw.height - 1;  /* (when the size is one a report can hold) */

		if (fw.width < 2 || fw.width > NVT_COORDINATE_MAX || fw.height < 2 || fw.height > NVT_COORDINATE_MAX) {
			say("nvt: the chip's %u x %u is no size a report can hold (its coordinates are 12 bits): the board's %u x %u stand\n",
			    fw.width, fw.height, panel_x, panel_y);
		} else if (largest_x != panel_x || largest_y != panel_y) {
			say("nvt: the board says %u x %u: the chip's own, %u x %u of %u x %u, are what its reports are scaled by\n", panel_x,
			    panel_y, largest_x, largest_y, fw.width, fw.height);
			panel_x = largest_x;
			panel_y = largest_y;
		} else {
			say("nvt: the chip's %u x %u: the largest coordinates %u x %u, as the board says\n", fw.width, fw.height, panel_x, panel_y);
		}
		/* the page is the event buffer's still (index 0x60 to 0x9a were read on it) */
		event_page = pages[i];
		return true;
	}
	/*
	 * The chip's page after its reset is the event buffer's, and the reports are read on it; the tries have left it on the
	 * last one. It is the first of them again -- the board's own chip's (the Alldocube U880's NT36523N: 0x2fd00) --, or
	 * every look until the next reset reads another page's bytes (run 34 of 2026-12-05: a second of 0xff, and a reset for it).
	 */
	if (!page_set(pages[0])) {
		say("nvt: the firmware's information reads whole on none of the pages this driver knows (%u tried), and the page 0x%x is "
		    "not the chip's again: %s\n", NVT_EVENT_PAGE_COUNT, pages[0], failed);
		return false;
	}
	say("nvt: the firmware's information reads whole on none of the pages this driver knows (%u tried): the chip is read on "
	    "the page it has after its reset, 0x%x\n", NVT_EVENT_PAGE_COUNT, pages[0]);
	event_page = pages[0];
	return true;
}

/* The page the reports are read on (identify()), as it is left: selected again after every reset of the chip, whose page
 * register is the reset's -- the mainline port's nvt_ts_set_page(): "it must be selected after every firmware boot". (Until
 * 2026-12-17 a chip reset for its trouble was read on the page the reset left, page 0: every look "not a report".) */
static bool
event_page_again(const char *after)
{
	if (event_page == 0 || page_set(event_page)) {
		return true;
	}
	say("nvt: the event page 0x%x cannot be selected again after %s: %s\n", event_page, after, failed);
	return false;
}

/* ---- the firmware: what the chip's boot loader is asked (this file's head, board/nvt_report.h) --------------------------------
 *
 * The NT36523N boots its firmware from a flash of its own, and Android's driver for it reads that flash's checksums at
 * every boot (Check_CheckSum_ISP) and writes its firmware file again when they differ from the file's (the Alldocube
 * U880's log has them differ each time: RD_Filechksum[0]=0x9EA5 against WR_Filechksum[0]=0xA71B, 2026-12-03). The same
 * is done here when the board's touch-i2c { } names the file (firmware) and boot-arg nvt_fw asks for it: the chip is
 * asked what its flash holds (nvt_fw=1: the file written only when that is other than the file's; nvt_fw=2: written
 * whatever it holds; nvt_fw=3: the chip's id asked as its driver's probe asks it, and nothing more; nvt_fw=4: the
 * checksums and the id asked, nothing written). Without nvt_fw the chip is taken as it boots, and nothing here is
 * written. A first run asks with 4: whether the chip's checksums are the file's under the rule of nvt_report.h is
 * what decides if there is ever anything to write (Android's own log has its driver's expectation differ from what the
 * chip said, on this very tablet: the rule here gave the chip's answer for the tablet's file, not the driver's).
 *
 * What is written is Novatek's own, Update_Firmware_ISP: into the boot loader, every sector of 4 KB erased, every page
 * of 256 bytes written to the chip's window and programmed with its checksum, the chip's checksums asked of what it
 * holds (Verify_Flash), its reset state cleared (nvt_clear_fw_reset_state), the reset command, and the state waited for.
 * nvt_report.h has every byte. The file is the tablet's own (novatek_ts_fw_u880.bin, /vendor/firmware), in the small
 * image's fw/.
 *
 * What it costs: the U880's 192 KB is 768 sectors and 768 pages -- some 7,000 transactions of at most 33 bytes on a bus
 * driven by hand, half a minute and more; the checksums alone are a second. A write that fails leaves the chip in its
 * boot loader with what was written of its flash: the reset command is given all the same, and Android's driver writes
 * the file again at its next boot. */

extern const uint8_t *hakios_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);   /* board/image.c */

#define BOOT_ANSWER_TRIES      21        /* Novatek's: a command's status asked that many times, a millisecond apart */
#define FLASH_IDLE_TRIES       101       /* ... the flash's status every 5 ms, that many times */
#define FLASH_READ_TRIES       6         /* ... a read's status every 50 ms, that many times */
#define BOOT_IDLE_MS           15        /* after the idle command */
#define BOOT_START_MS          20        /* after the boot loader's start is seen */
#define BOOT_RESUME_MS         10        /* ... the resumption */
#define CRC_STOP_TRIES         5         /* the CRC auto reboot's stopping, asked that many times (Novatek's six less the one it counts) */
#define ENABLE_US              100       /* before a page's write enable is asked for its status */
#define PROGRESS_EVERY         64        /* a line every so many sectors and pages */

static uint32_t firmware_asked;          /* nvt_fw=N */
static const uint8_t *firmware;          /* the file's bytes, where the small image lies in memory; NULL: none */
static uint32_t firmware_size;           /* what is to be written of it (nvt_fw_write_size) */

/* the boot loader's register pages are the firmware address's (0x01), whichever address the reports were found at */
static bool
boot_page(uint32_t page)
{
	const uint8_t bytes[3] = { 0xff, (uint8_t)(page >> 16), (uint8_t)(page >> 8) };

	return write_at(NVT_FIRMWARE_ADDRESS, bytes, sizeof(bytes));
}

enum boot_answer { BOOT_ANSWERED, BOOT_REFUSED, BOOT_SILENT };

/*
 * The boot loader's status after a command (nvt_report.h): asked `tries' times, `gap_us' before each, until it says 0xAA;
 * 0xEA is its refusal. Said when it is neither, and when nobody answers.
 */
static enum boot_answer
boot_wait(unsigned tries, uint32_t gap_us, const char *after)
{
	uint8_t status = 0;
	bool answered = false;

	for (unsigned attempt = 0; attempt < tries && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST); attempt++) {
		if (gap_us >= 1000) {
			wait_ms(gap_us / 1000);
		} else {
			spin_us(gap_us);
		}
		answered = read_at(HW_ADDRESS, 0x00, &status, 1, NULL);
		if (answered && status == NVT_BOOT_READY) {
			return BOOT_ANSWERED;
		}
		if (answered && status == NVT_BOOT_REFUSED) {
			say("nvt: the boot loader refuses after %s (0xea)\n", after);
			return BOOT_REFUSED;
		}
	}
	say("nvt: the boot loader does not say 0xaa after %s: %s\n", after, answered ? "it answers, but not with that" : failed);
	return BOOT_SILENT;
}

/* The flash's status asked for (0x05) until it is idle: 0xAA, then 0x00. FLASH_IDLE_TRIES times, 5 ms before each. */
static bool
flash_idle(const char *after)
{
	static const uint8_t command[2] = { 0x00, NVT_FLASH_STATUS };
	uint8_t status[2] = { 0, 1 };
	bool answered = false;

	for (unsigned attempt = 0; attempt < FLASH_IDLE_TRIES && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST); attempt++) {
		wait_ms(5);                           /* (spun on the run's way out, where the loop ends at its next turn) */
		if (!write_at(HW_ADDRESS, command, sizeof(command))) {
			break;
		}
		answered = read_at(HW_ADDRESS, 0x00, status, sizeof(status), NULL);
		if (!answered) {
			continue;
		}
		if (status[0] == NVT_BOOT_REFUSED) {
			break;
		}
		if (status[0] == NVT_BOOT_READY && status[1] == 0) {
			return true;
		}
	}
	say("nvt: the flash is not idle after %s: %s\n", after, answered ? (status[0] == NVT_BOOT_REFUSED ? "the boot loader refuses (0xea)" :
	    "it answers, but not with idle") : failed);
	return false;
}

/* the write enable (0x06), then its status: a millisecond before each asking before an erasure, 100 us before each
 * asking before a page's programming (Novatek's two) */
static bool
flash_enable_in(uint32_t gap_us)
{
	static const uint8_t command[2] = { 0x00, NVT_FLASH_WRITE_ENABLE };

	return write_at(HW_ADDRESS, command, sizeof(command)) && boot_wait(BOOT_ANSWER_TRIES, gap_us, "the write enable") == BOOT_ANSWERED;
}

static bool
flash_enable(void)
{
	return flash_enable_in(1000);
}

static bool
flash_enable_us(void)
{
	return flash_enable_in(ENABLE_US);
}

/*
 * The chip idle and out of its firmware, its CRC auto reboot seen to (nvt_report.h): Novatek's nvt_sw_reset_idle and
 * nvt_stop_crc_reboot, which come before everything else its driver asks of the chip.
 */
static bool
boot_idle(void)
{
	static const uint8_t idle[] = { 0x00, NVT_BOOT_IDLE };
	static const uint8_t stop[] = { NVT_NT36523_STOP_INDEX, NVT_BOOT_IDLE };
	uint8_t flag[3] = { 0, 0, 0 };
	bool off = false, answered = true;

	if (!write_at(HW_ADDRESS, idle, sizeof(idle))) {
		say("nvt: the boot loader's idle command: %s\n", failed);
		return false;
	}
	wait_ms(BOOT_IDLE_MS);
	/* the CRC auto reboot: off when 0xFC reads at its page; all ones there, and 0xA5 written to its register stops it */
	if (!boot_page(NVT_NT36523_CRC_PAGE & ~0xffu) || !read_at(NVT_FIRMWARE_ADDRESS, NVT_NT36523_CRC_INDEX, flag, sizeof(flag), NULL)) {
		say("nvt: the boot loader's CRC flag: %s\n", failed);
		return false;
	}
	off = flag[0] == 0xfc || !(flag[0] == 0xff && flag[1] == 0xff && flag[2] == 0xff);
	for (unsigned attempt = 0; !off && attempt < CRC_STOP_TRIES && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST); attempt++) {
		if (!write_at(HW_ADDRESS, idle, sizeof(idle)) || !write_at(HW_ADDRESS, idle, sizeof(idle))) {
			break;
		}
		wait_ms(1);
		if (!boot_page(NVT_NT36523_CRC_STOP & ~0xffu) || !write_at(NVT_FIRMWARE_ADDRESS, stop, sizeof(stop)) ||
		    !boot_page(NVT_NT36523_CRC_STOP & ~0xffu)) {
			break;
		}
		answered = read_at(NVT_FIRMWARE_ADDRESS, NVT_NT36523_STOP_INDEX, flag, 1, NULL);
		off = answered && flag[0] == NVT_BOOT_IDLE;
		if (!answered || off) {
			break;
		}
	}
	if (!off) {
		say("nvt: the boot loader's CRC auto reboot is not able to be stopped (%s): gone on\n", !answered ? failed :
		    answered && flag[0] == NVT_BOOT_IDLE ? "its register written, and its flag still not 0xfc" : "its register does not read 0xa5 back");
	}
	return true;
}

/*
 * The chip's id, as its driver's probe reads it (after the idle, before the boot loader is started): 0x35 to the boot
 * loader, then on the CRC flag's page six zeros written behind its index, twice, and six bytes read back from the index.
 */
static void
boot_id_said(void)
{
	static const uint8_t command[2] = { 0x00, 0x35 };
	uint8_t zeros[7] = { NVT_NT36523_CRC_INDEX, 0, 0, 0, 0, 0, 0 };
	uint8_t id[6];

	if (!write_at(HW_ADDRESS, command, sizeof(command))) {
		say("nvt: the boot loader's id command: %s\n", failed);
		return;
	}
	wait_ms(10);
	if (!boot_page(NVT_NT36523_CRC_PAGE & ~0xffu) || !write_at(NVT_FIRMWARE_ADDRESS, zeros, sizeof(zeros)) ||
	    !write_at(NVT_FIRMWARE_ADDRESS, zeros, sizeof(zeros)) || !read_at(NVT_FIRMWARE_ADDRESS, NVT_NT36523_CRC_INDEX, id, sizeof(id), NULL)) {
		say("nvt: the chip's id: %s\n", failed);
		return;
	}
	if (id[0] == 0xfc || (id[0] == 0xff && id[1] == 0xff && id[2] == 0xff)) {
		say("nvt: the chip's id does not read (its CRC flag still says %02x): the driver's probe would ask again\n", id[0]);
		return;
	}
	say("nvt: the chip's id: %02x %02x %02x %02x %02x %02x (%s)\n", id[0], id[1], id[2], id[3], id[4], id[5],
	    id[3] == 0x23 && id[4] == 0x65 && id[5] == 0x03 ? "NT36523" : "not a chip this driver has the map of");
}

/*
 * The boot loader started (`started': Update_Firmware_ISP does before it writes; Check_CheckSum_ISP, which only reads,
 * goes on from the idle alone) and out of power down (Resume_PD): ready for the flash's commands.
 */
static bool
boot_ready(bool started)
{
	static const uint8_t begin[] = { 0x00, NVT_BOOT_START, 0x01 };
	static const uint8_t resume[] = { 0x00, NVT_BOOT_RESUME };

	if (started) {
		if (!write_at(HW_ADDRESS, begin, sizeof(begin)) || boot_wait(BOOT_ANSWER_TRIES, 1000, "the boot loader's start") != BOOT_ANSWERED) {
			return false;
		}
		wait_ms(BOOT_START_MS);
	}
	if (!write_at(HW_ADDRESS, resume, sizeof(resume)) || boot_wait(BOOT_ANSWER_TRIES, 1000, "the resumption from power down") != BOOT_ANSWERED) {
		return false;
	}
	wait_ms(BOOT_RESUME_MS);
	return true;
}

static bool flash_checksum(uint32_t address, uint32_t n, uint16_t *checksum);

enum flash_holds { HOLDS_FILE, HOLDS_OTHER, HOLDS_UNSPOKEN };

/* what the chip's flash holds against the file: its checksums of the file's chunks of 64 KB (Check_CheckSum_ISP, Verify_Flash) */
static enum flash_holds
flash_holds_file(void)
{
	for (uint32_t chunk = 0; chunk < NVT_CHUNKS_MAX; chunk++) {
		uint64_t at = (uint64_t)chunk << 16, left;
		uint32_t n;
		uint16_t said = 0, expected;

		if (at >= firmware_size) {
			break;
		}
		left = (uint64_t)firmware_size - at;
		n = left < NVT_CHUNK_BYTES ? (uint32_t)left : NVT_CHUNK_BYTES;
		if (!flash_checksum(chunk << 16, n, &said)) {
			return HOLDS_UNSPOKEN;
		}
		expected = nvt_chunk_checksum(chunk, n, firmware + (chunk << 16));
		say("nvt: the chip's checksum of its firmware's chunk %u (%u bytes): 0x%04x, the file's 0x%04x%s\n", chunk, n, said, expected,
		    said == expected ? "" : ": not the file's");
		if (said != expected) {
			return HOLDS_OTHER;
		}
	}
	return HOLDS_FILE;
}

/*
 * The chip's checksum of `n' bytes of its flash from `address' (0x03, 0xAA within 50 ms, then the window's first two
 * bytes). False when the command is not taken (said).
 */
static bool
flash_checksum(uint32_t address, uint32_t n, uint16_t *checksum)
{
	uint8_t command[7] = { 0x00, NVT_FLASH_READ, (uint8_t)(address >> 16), (uint8_t)(address >> 8), (uint8_t)address,
	                       (uint8_t)((n - 1) >> 8), (uint8_t)(n - 1) };
	uint8_t status = 0, window[2] = { 0, 0 };
	bool answered = false;

	if (!write_at(HW_ADDRESS, command, sizeof(command))) {
		say("nvt: the flash's read command: %s\n", failed);
		return false;
	}
	for (unsigned attempt = 0; attempt < FLASH_READ_TRIES && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST); attempt++) {
		answered = read_at(HW_ADDRESS, 0x00, &status, 1, NULL);
		if (answered && status == NVT_BOOT_READY) {
			break;
		}
		wait_ms(50);
	}
	if (!answered || status != NVT_BOOT_READY) {
		say("nvt: the flash's read at 0x%06x is not taken: %s\n", address, answered ? "the boot loader does not say 0xaa" : failed);
		return false;
	}
	if (!boot_page(NVT_NT36523_WINDOW) || !read_at(NVT_FIRMWARE_ADDRESS, NVT_NT36523_WINDOW_INDEX, window, sizeof(window), NULL)) {
		say("nvt: the boot loader's window: %s\n", failed);
		return false;
	}
	*checksum = (uint16_t)(window[0] | window[1] << 8);
	return true;
}

/* every sector of 4 KB of the file's size erased (Erase_Flash) */
static bool
flash_erase(void)
{
	static const uint8_t unprotect[3] = { 0x00, NVT_FLASH_WRITE_STATUS, 0x00 };
	uint32_t sectors = (firmware_size + NVT_SECTOR_BYTES - 1) / NVT_SECTOR_BYTES;
	uint64_t began = now_us();

	if (!flash_enable()) {
		return false;
	}
	if (!write_at(HW_ADDRESS, unprotect, sizeof(unprotect)) ||
	    boot_wait(BOOT_ANSWER_TRIES, 1000, "the status register's clearing") != BOOT_ANSWERED || !flash_idle("the status register's clearing")) {
		return false;
	}
	for (uint32_t sector = 0; sector < sectors && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST); sector++) {
		uint32_t address = sector * NVT_SECTOR_BYTES;
		uint8_t erase[5] = { 0x00, NVT_FLASH_ERASE_SECTOR, (uint8_t)(address >> 16), (uint8_t)(address >> 8), (uint8_t)address };

		if (!flash_enable()) {
			return false;
		}
		if (!write_at(HW_ADDRESS, erase, sizeof(erase)) || boot_wait(BOOT_ANSWER_TRIES, 1000, "a sector's erasure") != BOOT_ANSWERED ||
		    !flash_idle("a sector's erasure")) {
			say("nvt: the sector at 0x%06x (%u of %u) not erased\n", address, sector + 1, sectors);
			return false;
		}
		if ((sector + 1) % PROGRESS_EVERY == 0) {
			say("nvt: erasing: %u of %u sectors, %u ms\n", sector + 1, sectors, (unsigned)((now_us() - began) / 1000));
		}
	}
	say("nvt: %u sectors erased in %u ms\n", sectors, (unsigned)((now_us() - began) / 1000));
	return true;
}

/* every page of 256 bytes written to the window and programmed (Write_Flash) */
static bool
flash_write(void)
{
	uint32_t pages = (firmware_size + NVT_PAGE_BYTES - 1) / NVT_PAGE_BYTES;
	uint8_t chunk[1 + NVT_WINDOW_CHUNK];
	uint64_t began = now_us();

	if (!boot_page(NVT_NT36523_WINDOW)) {
		say("nvt: the boot loader's window's page: %s\n", failed);
		return false;
	}
	for (uint32_t page = 0; page < pages && !__atomic_load_n(&leaving, __ATOMIC_SEQ_CST); page++) {
		uint32_t address = page * NVT_PAGE_BYTES, left = firmware_size - address;
		uint32_t n = left < NVT_PAGE_BYTES ? left : NVT_PAGE_BYTES;
		const uint8_t *bytes = firmware + address;
		uint8_t program[8] = { 0x00, NVT_FLASH_PROGRAM, (uint8_t)(address >> 16), (uint8_t)(address >> 8), (uint8_t)address,
			                   (uint8_t)((n - 1) >> 8), (uint8_t)(n - 1), nvt_page_checksum(address, n, bytes) };

		/* the page's write enable, then its bytes to the window, 32 at a time behind their index (the index counts up past 0xff) */
		if (!flash_enable_us()) {
			say("nvt: the page at 0x%06x: its write enable: %s\n", address, failed);
			return false;
		}
		for (uint32_t at = 0; at < n; at += NVT_WINDOW_CHUNK) {
			chunk[0] = (uint8_t)(2 + at);           /* (the window's index: its first two bytes are the checksum's) */
			for (unsigned i = 0; i < NVT_WINDOW_CHUNK; i++) {
				chunk[1 + i] = at + i < left ? bytes[at + i] : 0xff;      /* (past the file's end, as a blank flash reads) */
			}
			if (!write_at(NVT_FIRMWARE_ADDRESS, chunk, sizeof(chunk))) {
				say("nvt: the page at 0x%06x: its bytes to the window: %s\n", address, failed);
				return false;
			}
		}
		if (!write_at(HW_ADDRESS, program, sizeof(program))) {
			say("nvt: the page at 0x%06x: its programming: %s\n", address, failed);
			return false;
		}
		if (boot_wait(BOOT_ANSWER_TRIES, 1000, "a page's programming") != BOOT_ANSWERED) {
			say("nvt: the page at 0x%06x (%u of %u) not programmed: checksum 0x%02x refused\n", address, page + 1, pages, program[7]);
			return false;
		}
		if (!flash_idle("a page's programming")) {
			return false;
		}
		if ((page + 1) % PROGRESS_EVERY == 0) {
			say("nvt: writing: %u of %u pages, %u ms\n", page + 1, pages, (unsigned)((now_us() - began) / 1000));
		}
	}
	say("nvt: %u pages written in %u ms\n", pages, (unsigned)((now_us() - began) / 1000));
	return true;
}

enum firmware_outcome { FIRMWARE_KEPT, FIRMWARE_WRITTEN, FIRMWARE_FAILED };

/*
 * After the firmware's reset command, the chip's reset state -- and first, for a chip that was found at the hardware
 * address (in its boot loader), where it answers now: brought to run its firmware, it answers at the firmware's.
 * False, said, when nobody answers or the chip is still in its boot loader.
 */
static bool
firmware_running(const char *after)
{
	uint8_t data[NVT_PROBE_BYTES];
	uint8_t address;

	if (data_address == NVT_FIRMWARE_ADDRESS) {
		return reset_state_wait(after, RESET_STATE_TRIES);
	}
	address = address_probe(data);
	if (address == 0) {
		say("nvt: after %s: nobody answers at %s: the firmware does not run\n", after, asked_at());
		return false;
	}
	data_address = address;
	address_said(after, address, "", data);
	return reset_state_wait(after, RESET_STATE_TRIES);
}

/*
 * nvt_fw asked for (this section's head): the chip asked what its flash holds, the file written when it is to be, and the
 * chip back in its firmware with its reset state waited for. The chip is out of its firmware from here until the reset
 * command at the end, which is given on every way out.
 */
static enum firmware_outcome
firmware_brought(void)
{
	static const uint8_t clear[] = { NVT_REG_RESET_STATE, 0x00 };
	enum flash_holds holds = HOLDS_UNSPOKEN;
	bool written = firmware_asked >= 2;       /* nvt_fw=2: whatever the chip holds */
	uint64_t began;

	if (!boot_idle()) {
		reset_command();
		return FIRMWARE_FAILED;
	}
	if (firmware_asked == 3) {
		/* nvt_fw=3: the probe's own asking of the chip's id, and nothing more (its driver's probe, in its order) */
		boot_id_said();
	} else {
		/* (Check_CheckSum_ISP's order from the idle: the resumption, no start of the boot loader) */
		if (!boot_ready(false)) {
			reset_command();
			return FIRMWARE_FAILED;
		}
		holds = flash_holds_file();
		if (firmware_asked == 4) {
			/* nvt_fw=4: asked what it holds, and nothing written whatever that is */
			say("nvt: nvt_fw=4: nothing written\n");
		} else if (holds == HOLDS_FILE && !written) {
			say("nvt: the chip's flash holds the file's firmware (%u bytes): nothing written\n", firmware_size);
		} else {
			if (holds == HOLDS_OTHER) {
				say("nvt: the chip's flash holds another firmware than the file's: the file's is written\n");
			} else if (holds == HOLDS_UNSPOKEN) {
				say("nvt: the chip does not say what its flash holds: the file's is written\n");
			}
			began = now_us();
			/* Update_Firmware_ISP from its first command, whatever state the reads left: the idle, the CRC flag, the
			 * start, the resumption */
			if (!boot_idle() || !boot_ready(true) || !flash_erase() || !flash_write()) {
				say("nvt: the file's firmware not written (%u ms): the chip reset out of its boot loader with what its "
				    "flash holds\n", (unsigned)((now_us() - began) / 1000));
				reset_command();
				return FIRMWARE_FAILED;
			}
			say("nvt: the file's %u bytes written in %u ms\n", firmware_size, (unsigned)((now_us() - began) / 1000));
			if (flash_holds_file() != HOLDS_FILE) {
				say("nvt: written, and the chip's checksums do not say the file's: the chip reset all the same\n");
				reset_command();
				return FIRMWARE_FAILED;
			}
			/* its reset state cleared on its information's page, as before its boot loader's reset (nvt_clear_fw_reset_state) */
			if (!boot_page(NVT_NT36523_PAGE) || !write_at(NVT_FIRMWARE_ADDRESS, clear, sizeof(clear))) {
				say("nvt: the reset state not cleared: %s\n", failed);
			}
		}
	}
	if (!reset_command() || !firmware_running("the reset command")) {
		return FIRMWARE_FAILED;
	}
	if (firmware_asked == 4) {
		/* ... and then, the chip back in its firmware, its id as its driver's probe asks it: the first of its commands on */
		if (boot_idle()) {
			boot_id_said();
		}
		if (!reset_command() || !firmware_running("the reset command, after the id")) {
			return FIRMWARE_FAILED;
		}
	}
	return firmware_asked >= 3 || (holds == HOLDS_FILE && !written) ? FIRMWARE_KEPT : FIRMWARE_WRITTEN;
}

/* the file from the small image's fw/ (board/image.c), looked at as a firmware of the family's */
static void
firmware_load(void)
{
	uint64_t size = 0;
	uint32_t write;
	const uint8_t *file = hakios_image_file("fw", WIRED->firmware, &size, NULL);

	if (file == NULL) {
		say("nvt: no fw/%s in the small image: the chip is taken as it boots\n", WIRED->firmware);
		return;
	}
	write = nvt_fw_write_size(file, (uint32_t)size);
	if (write == 0 || (write & (NVT_SECTOR_BYTES - 1)) != 0) {
		say("nvt: fw/%s (%llu bytes): no block of 4 KB from the third on ends in NVT: not a firmware of the family's; the chip is "
		    "taken as it boots\n", WIRED->firmware, size);
		return;
	}
	firmware = file;
	firmware_size = write;
	say("nvt: the firmware fw/%s: %llu bytes, %u to write; its last block begins %02x %02x (a version and its complement: %u)\n",
	    WIRED->firmware, size, write, file[write - NVT_SECTOR_BYTES], file[write - NVT_SECTOR_BYTES + 1], file[write - NVT_SECTOR_BYTES]);
}

static uint32_t steps = 5;              /* nvt_steps=N */
static uint32_t first_wait_ms = 20000;  /* nvt_wait_ms=N: how long the chip is asked after its first reset, the line untouched meanwhile */
static uint32_t settle_ms;              /* nvt_settle_ms=N: from the supplies asked for to the reset let go (the board's 10) */
static uint32_t porz_ms;                /* nvt_porz_ms=N: the chip's four lines driven low that long before its supplies are asked for */
static uint32_t porz_hold_ms = 500;     /* nvt_porz_hold_ms=N: ... and kept low that long after, the reset with them */
static uint32_t analog_mv;              /* nvt_mv=N: the analog supply's millivolts (the board's) */
static bool all_slots;                  /* nvt_all_slots=1 */

#ifndef HAKIOS_MMIO_TEST
/*
 * nvt_scan=11 (the Alldocube U880, 2026-12-04; after the mainline port of this tablet, revolverXD/u880-mainline -- its panel
 * driver panel-alldocube-u880.c and its touch driver): the panel's power cycled, and the chip asked as the panel's follower.
 *
 * The chip is not next to the panel, it is the panel's other half: one Novatek TDDI, fed by the panel's vddio (L8: the panel's
 * only regulator in the mainline port's device tree, and the touch node's iovcc), its bias switched by enp (gpio19) and enn
 * (gpio20), both halves reset by the panel's reset (gpio177, low in reset). The boot loader lights the panel and nothing in
 * the chain switches it off again; the mainline port's driver says of that: "the two Novatek ICs never see a power-on reset.
 * That is the boot lottery", and powers the panel down first whenever the boot loader left it on. No run here ever took the
 * panel's power away: the chip was asked with its vddio on since the boot loader's first light. The order is the stock one
 * (u880_power_off, u880_prepare):
 *   off: the panel's reset low, enn low, 5 ms, enp low, vddio off -- and the chip's lines meanwhile: its reset low, its bus
 *        and its interrupt let go with no pull of their own;
 *   on:  vddio on, 20 ms, enp high, 5 ms, enn high, 10 ms, the panel's reset high 10 ms, low 10 ms, high 10 ms.
 * The panel's init commands follow there; none are sent here (the picture is not this run's: the boot loader lights the
 * panel again on the way back). Then as the touch driver, the panel's follower (nvt_ts_init_device): the chip's reset let
 * go, 50 ms, and every 10 ms the event page it names (0x2FD00) selected and the reset state (0x60) read until it says
 * 0xA1 to 0xAF; the parameters read once it does. No other rail is voted; the panel's three pins, its vddio and the chip's
 * pins are as found at the end.
 *
 * nvt_scan=12: the same, with the chip's own two rails (the board's io_supply and analog_supply, off all along the chain --
 * nvt_scan=11 asked with them off) switched on with the panel's vddio, before the panel's reset sequence.
 */
#define PIN_PANEL_RESET         177u   /* the panel's reset: both Novatek halves' (low in reset) */
#define PIN_PANEL_ENP           19u    /* the bias's enp */
#define PIN_PANEL_ENN           20u    /* the bias's enn */
#define PANEL_VDDIO             "ldob8"   /* the panel's vddio: the chip's iovcc */
#define PANEL_EVENT_PAGE        0x2FD00u  /* where this chip keeps its event page (the mainline port's finding) */

static void
panel_lines_said(const char *when)
{
	say("nvt: %s: the panel's reset %u, enp %u, enn %u; the chip's data %u, clock %u, interrupt %u, reset %u\n", when,
	    gpio_get(PIN_PANEL_RESET), gpio_get(PIN_PANEL_ENP), gpio_get(PIN_PANEL_ENN), gpio_get(PIN_SDA), gpio_get(PIN_SCL),
	    gpio_get(PIN_INT), gpio_get(PIN_RESET));
}

/* (TEMPORARY, with nvt_scan=11) the bus by hand on two other chips of the tablet, where the mainline port's device tree has
 * them: qupv3_se0, gpio52 and gpio53 -- the USB redriver (0x1C) and the audio codec's USB switch (0x0E). Read only: whether
 * a bus by hand reaches anything on this tablet at all. */
static void
another_bus_asked(void)
{
	static const uint8_t addresses[2] = { 0x1c, 0x0e };
	struct i2c_gpio bus = { .sda = 52, .scl = 53 };

	say("nvt: the bus by hand on two other chips of the tablet (qupv3_se0, gpio52 and gpio53):\n");
	for (unsigned a = 0; a < 2; a++) {
		uint8_t values[4] = { 0xff, 0xff, 0xff, 0xff };
		bool answered;

		if (!i2c_gpio_take(&bus)) {
			say("nvt: se0 is not at rest (gpio%u reads %u, gpio%u reads %u): not touched\n", bus.sda,
			    i2c_gpio_level(bus.sda), bus.scl, i2c_gpio_level(bus.scl));
			continue;
		}
		i2c_gpio_start(&bus);
		answered = i2c_gpio_write(&bus, (uint8_t)(addresses[a] << 1));
		if (answered) {
			(void)i2c_gpio_write(&bus, 0x00);
			i2c_gpio_start(&bus);
			answered = i2c_gpio_write(&bus, (uint8_t)(addresses[a] << 1 | 1));
		}
		for (unsigned i = 0; i < 4; i++) {
			values[i] = answered ? i2c_gpio_read(&bus, i + 1 < 4) : 0xff;
		}
		i2c_gpio_stop(&bus);
		i2c_gpio_give_back(&bus);
		say("nvt: 0x%02x: %s", addresses[a], answered ? "answers; 0x00 to 0x03 read" : "nobody acknowledged");
		if (answered) {
			say(": %02x %02x %02x %02x", values[0], values[1], values[2], values[3]);
		}
		say("\n");
	}
}

/* The chip asked as the panel's follower, the mainline port's touch driver's way (nvt_ts_init_device): the chip's reset let
 * go, 50 ms, and every 10 ms the event page it names (0x2FD00) selected and the reset state (0x60) read until the chip
 * answers; then the parameters. Where nobody answers: the stock driver's first words to the boot loader's address. */
static bool
follower_asked(void)
{
	static const uint8_t enter[2] = { 0x00, 0x69 };      /* the stock driver's first words to the chip (nvt_bootloader_reset) */
	uint32_t asked_ms = 50, acks, n = 0;
	uint8_t state = 0, parameters[15], at62[2] = { 0xff, 0xff };
	bool answered = false;
	char text[64];

	/* the chip, as the panel's follower */
	data_address = NVT_FIRMWARE_ADDRESS;
	int_rest();
	gpio_output(PIN_RESET, true, PULL_NONE, 8);
	say("nvt: the chip's reset let go, the interrupt's line as nvt_int=%u has it; 50 ms, then every 10 ms the event page 0x2FD00 "
	    "selected and the reset state (0x60) read\n", int_at_power);
	wait_ms(50);
	while (!answered && asked_ms <= 500) {
		answered = page_set(PANEL_EVENT_PAGE) && read_at(NVT_FIRMWARE_ADDRESS, NVT_REG_RESET_STATE, &state, 1, &acks);
		if (!answered) {
			wait_ms(10);
			asked_ms += 10;
		}
	}
	if (!answered) {
		bool taken;

		say("nvt: still nobody at 0x01 for 500 ms after its reset was let go (nobody acknowledged)\n");
		taken = write_at(0x62, enter, sizeof enter);
		wait_ms(35);
		if (read_at(0x62, 0x00, at62, sizeof at62, &acks)) {
			say("nvt: at 0x62: 0x00, 0x01 read %02x %02x\n", at62[0], at62[1]);
		} else if (taken) {
			say("nvt: at 0x62: the stock driver's {0x00, 0x69} was acknowledged, but 0x00 and 0x01 were not\n");
		} else {
			say("nvt: at 0x62 nobody acknowledged either\n");
		}
	} else {
		say("nvt: the chip answers at 0x01, %u ms after its reset let go: its reset state 0x%02x%s\n", asked_ms, state,
		    state >= 0xa1 && state <= 0xaf ? " (0xA1 to 0xAF: its firmware is up)" : "");
		line_said("with the chip answering");
		if (page_set(PANEL_EVENT_PAGE) && read_at(NVT_FIRMWARE_ADDRESS, 0x00, parameters, sizeof parameters, NULL)) {
			for (unsigned i = 0; i < sizeof parameters && n + 3 < sizeof text; i++) {
				n += (unsigned)snprintf(text + n, sizeof text - n, "%02x ", parameters[i]);
			}
			say("nvt: its parameters, 0x00 to 0x0e: %s(chip id at 0x0e: 0x%02x; the mainline port's is 0x08)\n", text,
			    parameters[0x0e]);
		}
	}
	line_said("at the end");
	return answered;
}

/*
 * nvt_scan=13 (TEMPORARY, the Alldocube U880, 2026-12-04): the panel's reset line alone, the panel's power untouched.
 * In nvt_scan=11 and 12 the kernel drove gpio177 high after the panel's power cycle, and the pin read 0 for as long as it was
 * looked at: the panel never left reset, and those two runs say nothing of the chip. Here: the line as the kernel found it;
 * let go by the kernel (an input with no pull), which says what is on the net when it is not driven; driven low 10 ms and
 * high again, read as it rises; then the chip asked as the panel's follower -- the mainline port's own first case, a panel
 * reset with the panel's power never taken away (its "boot lottery"). First the two DSI links read, controllers and PHYs:
 * their state while the picture is the boot loader's, for the day the links are to be stopped.
 */
/* The links' controllers and PHYs, and the display controller's interface that feeds them: the SoC file's display { }
 * (the panel's controller, intf1). The SoC's second controller is 8 KB past its first, each PHY 4 KB past its own. */
#define DSI_LINK(n)             (hakios_board()->backlight.dsi + 0x2000u * (n))
#define DSI_PHY(n)              (DSI_LINK(n) + 0x1000u)
#define DPU_INTF1               (hakios_board()->display.intf)

static void
links_said(void)
{
	const struct { const char *name; uint32_t base; uint32_t offsets[6]; } blocks[4] = {
		{ "dsi0", DSI_LINK(0), { 0x000, 0x004, 0x008, 0x00c, 0x010, 0x014 } },
		{ "dsi1", DSI_LINK(1), { 0x000, 0x004, 0x008, 0x00c, 0x010, 0x014 } },
		{ "phy0", DSI_PHY(0), { 0x000, 0x004, 0x008, 0x00c, 0x0ac, 0x14c } },
		{ "phy1", DSI_PHY(1), { 0x000, 0x004, 0x008, 0x00c, 0x0ac, 0x14c } },
	};

	say("nvt: the two DSI links read (the picture is the boot loader's; the panel driver of the mainline port reads them live):\n");
	for (unsigned b = 0; b < 4; b++) {
		vm_offset_t at = ml_io_map(blocks[b].base, 0x1000);
		uint32_t v[6];

		if (at == 0) {
			say("nvt: %s: not mapped\n", blocks[b].name);
			continue;
		}
		for (unsigned i = 0; i < 6; i++) {
			v[i] = rd(at + blocks[b].offsets[i]);
		}
		say("nvt: %s: %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x\n", blocks[b].name,
		    blocks[b].offsets[0], v[0], blocks[b].offsets[1], v[1], blocks[b].offsets[2], v[2], blocks[b].offsets[3], v[3],
		    blocks[b].offsets[4], v[4], blocks[b].offsets[5], v[5]);
	}
}

static void
reset_line_asked(void)
{
	static const uint32_t waits[] = { 0, 10, 90, 900, 9000 };   /* between the looks: at 0, 10 us, 100 us, 1 ms, 10 ms */
	uint32_t cfg = rd(GPIO_CFG(PIN_PANEL_RESET)), io = rd(GPIO_IO(PIN_PANEL_RESET)), now;
	unsigned seen = 0;

	say("nvt: the panel's reset line alone (gpio%u): as found function %u, pull %u, %s, reads %u\n", PIN_PANEL_RESET,
	    (cfg >> 2) & 15, cfg & 3, (cfg & CFG_OUTPUT) ? (io & 2 ? "drives high" : "drives low") : "input", io & 1);
	gpio_configure(PIN_PANEL_RESET, 0, PULL_NONE, 8, false);
	spin_us(10);
	say("nvt: let go by the kernel (an input with no pull): 10 us on %u", gpio_get(PIN_PANEL_RESET));
	wait_ms(1);
	say(", 1 ms on %u\n", gpio_get(PIN_PANEL_RESET));
	wr(GPIO_IO(PIN_PANEL_RESET), io & 2);
	wr(GPIO_CFG(PIN_PANEL_RESET), cfg);
	spin_us(10);
	say("nvt: as found again: reads %u\n", gpio_get(PIN_PANEL_RESET));
	gpio_output(PIN_PANEL_RESET, false, PULL_NONE, 8);
	wait_ms(10);
	gpio_output(PIN_PANEL_RESET, true, PULL_NONE, 8);
	for (unsigned i = 0; i < 5; i++) {
		spin_us(waits[i]);
		seen |= (unsigned)gpio_get(PIN_PANEL_RESET) << i;
	}
	say("nvt: driven low 10 ms and high again: reads %u %u %u %u %u at 0, 10 us, 100 us, 1 ms, 10 ms\n", seen & 1,
	    (seen >> 1) & 1, (seen >> 2) & 1, (seen >> 3) & 1, (seen >> 4) & 1);
	wait_ms(200);
	now = rd(GPIO_CFG(PIN_PANEL_RESET));
	say("nvt: 200 ms on, driven high still: reads %u (its config: function %u, pull %u, %u mA, %s)\n", gpio_get(PIN_PANEL_RESET),
	    (now >> 2) & 15, now & 3, (((now >> 6) & 7) + 1) * 2, (now & CFG_OUTPUT) ? "output" : "input");
	follower_asked();
	wr(GPIO_IO(PIN_PANEL_RESET), io & 2);
	wr(GPIO_CFG(PIN_PANEL_RESET), cfg);
	say("nvt: the panel's reset line as found\n");
}

static void
panel_cycled(void)
{
	static const unsigned pins[3] = { PIN_PANEL_RESET, PIN_PANEL_ENP, PIN_PANEL_ENN };
	static const char *const names[3] = { "the panel's reset", "the bias's enp", "the bias's enn" };
	uint32_t found_cfg[3], found_io[3], vddio_at = 0;
	bool vddio;

	bus_record();                 /* the bus's two pins as the chain left them, before they are let go below */
	for (unsigned i = 0; i < 3; i++) {
		found_cfg[i] = rd(GPIO_CFG(pins[i]));
		found_io[i] = rd(GPIO_IO(pins[i]));
		say("nvt: gpio%u (%s) as found: function %u, pull %u, %s, reads %u\n", pins[i], names[i], (found_cfg[i] >> 2) & 15,
		    found_cfg[i] & 3, (found_cfg[i] & CFG_OUTPUT) ? (found_io[i] & 2 ? "drives high" : "drives low") : "input",
		    found_io[i] & 1);
	}

	/* off, the stock order */
	gpio_output(PIN_PANEL_RESET, false, PULL_NONE, 8);
	gpio_output(PIN_PANEL_ENN, false, PULL_NONE, 8);
	wait_ms(5);
	gpio_output(PIN_PANEL_ENP, false, PULL_NONE, 8);
	gpio_output(PIN_RESET, false, PULL_NONE, 8);
	gpio_configure(PIN_SDA, 0, PULL_NONE, 2, false);
	gpio_configure(PIN_SCL, 0, PULL_NONE, 2, false);
	gpio_configure(PIN_INT, 0, PULL_NONE, 2, false);
	vddio = supply_on(PANEL_VDDIO, 1800, &vddio_at);
	if (vddio) {
		supply_off(PANEL_VDDIO, &vddio_at);
	}
	say("nvt: the panel off for %u ms: its reset, enn and enp low%s; the chip's reset low, its bus and interrupt let go\n",
	    panel_off_ms, vddio ? ", its vddio off" : " (its vddio is not switched here)");
	wait_ms(2);
	panel_lines_said("with the panel off, 2 ms on");
	wait_ms(panel_off_ms);
	panel_lines_said("with the panel off, just before it comes on");

	/* on, the stock order */
	if (vddio) {
		(void)supply_on(PANEL_VDDIO, 1800, &vddio_at);
	}
	wait_ms(20);
	if (chip_supplies_cycled) {
		if (WIRED->io_supply != NULL) {
			(void)supply_on(WIRED->io_supply, IO_MILLIVOLTS, &io_supply_at);
		}
		if (WIRED->analog_supply != NULL) {
			(void)supply_on(WIRED->analog_supply, analog_mv, &analog_supply_at);
		}
		wait_ms(5);
	}
	gpio_output(PIN_PANEL_ENP, true, PULL_NONE, 8);
	wait_ms(5);
	gpio_output(PIN_PANEL_ENN, true, PULL_NONE, 8);
	wait_ms(10);
	gpio_output(PIN_PANEL_RESET, true, PULL_NONE, 8);
	wait_ms(10);
	gpio_output(PIN_PANEL_RESET, false, PULL_NONE, 8);
	wait_ms(10);
	gpio_output(PIN_PANEL_RESET, true, PULL_NONE, 8);
	say("nvt: the panel on again in the stock order (vddio, 20 ms, enp, 5 ms, enn, 10 ms, its reset high 10 ms, low 10 ms, "
	    "high 10 ms); its init commands are not this run's\n");
	panel_lines_said("after the panel's reset sequence");
	wait_ms(100);
	panel_lines_said("100 ms after it");
	wait_ms(100);
	panel_lines_said("200 ms after it");

	/* the chip, as the panel's follower */
	follower_asked();
	for (unsigned i = 0; i < 3; i++) {
		wr(GPIO_IO(pins[i]), found_io[i] & 2);        /* the level first, as gpio_output() */
		wr(GPIO_CFG(pins[i]), found_cfg[i]);
	}
	say("nvt: the panel's three pins as found; its vddio on\n");
}
#endif /* HAKIOS_MMIO_TEST */

#ifndef HAKIOS_MMIO_TEST
/*
 * nvt_scan=14 (TEMPORARY, the Alldocube U880, 2026-12-04): the panel's two DSI links and its reset.
 * nvt_scan=13 found the panel's reset line (gpio177) unreadable high once it had been driven low: the panel never left
 * reset. The boot loader and the mainline port reset the panel while its links carry no video (the boot loader before its
 * first frame, the mainline port before its video is on); here the video of the boot loader's picture streams into the
 * panel throughout. So: the links read (this generation's registers are four bytes past mainline's register database --
 * 0x04 is DSI_CTRL and 0x11c CLK_CTRL, as the stock driver's dsi_ctrl_hw_cmn_ctrl_en writes them; 0x00 is the version,
 * 2.8.0); the video taken off both links, the panel's reset made the stock way, and the chip asked as the panel's
 * follower; and where nobody answers, the whole panel off and on again with its links idle -- the panel's avdd too
 * (display_panel_avdd of the stock device tree: the PMIC at 3, its GPIO 8, which the stock kernel drives high at every
 * boot, and the chain here leaves an input pulled down). Everything is as found at the end.
 */
#define DSI_CTRL                0x004u
#define DSI_STATUS0             0x008u
#define DSI_FIFO_STATUS         0x00cu
#define DSI_LANE_STATUS         0x0a8u   /* what the lanes are doing: Android's, a picture showing, 00001f18 */
#define DSI_LANE_CTRL           0x0acu   /* what is asked of them */
#define DSI_CLK_CTRL            0x11cu
#define DSI_CLK_STATUS          0x120u
#define DSI_CTRL_VIDEO_MODE_EN  (1u << 1)
#define DSI_CLK_EVERYTHING      0x2000b3fu   /* what the stock driver ORs in around its own words there */
#define PANEL_AVDD_SLAVE        3
#define PANEL_AVDD_PID          0x8f
#define GPIO_MODE_CTL           0x40
#define GPIO_MOST               7            /* 0x40 to 0x46: mode, vin, pull, (0x43), out source, out, enable */

static vm_offset_t dsi_at[2];
static uint32_t dsi_ctrl_found[2], dsi_clk_found[2];

static void
dsi_links_map(void)
{
	if (dsi_at[0] == 0) {
		for (unsigned i = 0; i < 2; i++) {
			dsi_at[i] = ml_io_map(DSI_LINK(i), 0x1000);
		}
	}
}

static void
dsi_links_said(const char *when)
{
	dsi_links_map();
	for (unsigned i = 0; i < 2; i++) {
		if (dsi_at[i] == 0) {
			say("nvt: dsi%u: not mapped\n", i);
			continue;
		}
		say("nvt: dsi%u %s: version %08x, ctrl %08x, status %08x, fifo %08x, lane status %08x, lane ctrl %08x, clk ctrl %08x, "
		    "clk status %08x\n", i, when, rd(dsi_at[i] + 0x000), rd(dsi_at[i] + DSI_CTRL), rd(dsi_at[i] + DSI_STATUS0),
		    rd(dsi_at[i] + DSI_FIFO_STATUS), rd(dsi_at[i] + DSI_LANE_STATUS), rd(dsi_at[i] + DSI_LANE_CTRL),
		    rd(dsi_at[i] + DSI_CLK_CTRL), rd(dsi_at[i] + DSI_CLK_STATUS));
	}
}

/*
 * The video of both links off -- the controllers left enabled, in command mode, the state the boot loader sends the panel
 * its init in -- and on again as found. Around each word the controller's clocks are on, as the stock driver has them
 * around its own.
 */
static void
dsi_video(bool on)
{
	dsi_links_map();
	for (unsigned i = 0; i < 2; i++) {
		uint32_t clk, ctrl;

		if (dsi_at[i] == 0) {
			continue;
		}
		clk = rd(dsi_at[i] + DSI_CLK_CTRL);
		ctrl = rd(dsi_at[i] + DSI_CTRL);
		if (on) {
			ctrl = dsi_ctrl_found[i];
			clk = dsi_clk_found[i];
		} else {
			dsi_ctrl_found[i] = ctrl;
			dsi_clk_found[i] = clk;
			wr(dsi_at[i] + DSI_CLK_CTRL, clk | DSI_CLK_EVERYTHING);
			ctrl &= ~DSI_CTRL_VIDEO_MODE_EN;
		}
		wr(dsi_at[i] + DSI_CTRL, ctrl);
		wr(dsi_at[i] + DSI_CLK_CTRL, clk);
	}
}

/* one register of one peripheral of one slave written, through its channel's registers for writing: NULL, or what went wrong */
static const char *
pmic_reg_write(uint8_t slave, uint8_t pid, uint8_t reg, uint8_t value)
{
	static vm_offset_t writing[16][256];
	const char *problem;
	uint16_t channel = channel_of[slave][pid];

	if (channel == 0) {
		return "no channel reaches it";
	}
	if (writing[slave][pid] == 0) {
		/* (a mapping takes locks the arbiter's forbids: none is held here) */
		writing[slave][pid] = hakios_spmi_map_write(&arbiter, channel - 1);
		if (writing[slave][pid] == 0) {
			return "the channel's registers for writing are not mapped";
		}
	}
	hakios_spmi_lock();
	problem = hakios_spmi_write(writing[slave][pid], reg, value);
	hakios_spmi_unlock();
	return problem;
}

static uint8_t avdd_found[GPIO_MOST];
static bool avdd_reached, avdd_ours;   /* a channel reaches the avdd's GPIO; one of this system's, so that it may be switched */

static void
avdd_taken(void)
{
	uint16_t channel;

	avdd_reached = avdd_ours = false;
	memset(avdd_found, 0, sizeof avdd_found);
	if (!pmic_snoop_map() || (channel = channel_of[PANEL_AVDD_SLAVE][PANEL_AVDD_PID]) == 0) {
		return;
	}
	avdd_reached = true;
	if (!pmic_read(PANEL_AVDD_SLAVE, PANEL_AVDD_PID, GPIO_MODE_CTL, avdd_found, sizeof avdd_found)) {
		return;
	}
	avdd_ours = hakios_spmi_channel_owner(&arbiter, channel - 1) == arbiter.system;
}

/*
 * The panel's avdd switched as the stock kernel has it (on: its GPIO an output, driven, high) or driven low (off);
 * with -1 the GPIO's seven registers as found. Only where a channel of this system reaches it: a channel of another
 * system's is not written through (a write to the charger PMIC's through one, nvt_scan=9, was an asynchronous error).
 */
static void
avdd_set(int on)
{
	const uint8_t s = PANEL_AVDD_SLAVE, p = PANEL_AVDD_PID;
	const uint8_t order[6] = { 0x41, 0x42, 0x43, 0x45, 0x46, 0x44 };
	const char *problem = NULL;

	if (!avdd_ours) {
		return;
	}
	for (unsigned i = 0; i < 6 && problem == NULL; i++) {
		uint8_t reg = order[i], value = avdd_found[reg - GPIO_MODE_CTL];

		if (on >= 0) {
			switch (reg) {
			case 0x41:
				value = 0x01;                                /* vin 1: the stock device tree's power-source */
				break;
			case 0x42:
				value = 0x05;                                /* no pull: its bias-disable */
				break;
			case 0x45:
				value = 0x03;                                /* driven hard: its drive-strength 3 */
				break;
			case 0x44:
				value = (uint8_t)((value & 0x7f) | (on ? 0x80 : 0));   /* the constant level: [7] */
				break;
			case 0x46:
				value |= 0x80;                               /* the GPIO on: [7] */
				break;
			default:
				break;
			}
		}
		problem = pmic_reg_write(s, p, reg, value);
	}
	if (problem == NULL) {
		problem = pmic_reg_write(s, p, GPIO_MODE_CTL, on >= 0 ? 0x01 : avdd_found[0]);   /* an output; as found */
	}
	if (problem != NULL) {
		say("nvt: the panel's avdd: its GPIO would not take %s: %s\n", on > 0 ? "on" : on == 0 ? "off" : "its words as found",
		    problem);
	}
}

/* the panel's reset low 10 ms and let go; the line read as it rises (a bit each at 0, 10 us, 100 us, 1 ms, 10 ms) */
static unsigned
panel_reset_pulse(void)
{
	static const uint32_t waits[] = { 0, 10, 90, 900, 9000 };
	unsigned seen = 0;

	gpio_output(PIN_PANEL_RESET, false, PULL_NONE, 8);
	wait_ms(10);
	gpio_output(PIN_PANEL_RESET, true, PULL_NONE, 8);
	for (unsigned i = 0; i < 5; i++) {
		spin_us(waits[i]);
		seen |= (unsigned)gpio_get(PIN_PANEL_RESET) << i;
	}
	return seen;
}

static void
panel_probed(void)
{
	static const unsigned bias[2] = { PIN_PANEL_ENP, PIN_PANEL_ENN };
	uint32_t reset_cfg = rd(GPIO_CFG(PIN_PANEL_RESET)), reset_io = rd(GPIO_IO(PIN_PANEL_RESET));
	uint32_t found_cfg[2], found_io[2], vddio_at = 0, seen;
	bool vddio, answered;

	bus_record();
	for (unsigned i = 0; i < 2; i++) {
		found_cfg[i] = rd(GPIO_CFG(bias[i]));
		found_io[i] = rd(GPIO_IO(bias[i]));
	}
	avdd_taken();
	say("nvt: the panel's avdd (display_panel_avdd of the stock device tree): the PMIC at %u, its GPIO %02x, as found: mode %02x, "
	    "vin %02x, pull %02x, %02x, out source %02x, out %02x, enable %02x%s\n", PANEL_AVDD_SLAVE, PANEL_AVDD_PID, avdd_found[0],
	    avdd_found[1], avdd_found[2], avdd_found[3], avdd_found[4], avdd_found[5], avdd_found[6],
	    !avdd_reached ? "; no channel reaches it: not switched here" :
	    avdd_ours ? "; a channel of this system's: switched here" : "; only another system's channel reaches it: not switched here");
	dsi_links_said("as found");

	/* the links' video off, the panel's reset made, the chip asked */
	dsi_video(false);
	wait_ms(20);
	dsi_links_said("with the video off");
	gpio_output(PIN_RESET, false, PULL_NONE, 8);
	seen = panel_reset_pulse();
	say("nvt: the panel's reset, low 10 ms and let go, with the links idle: the line reads %u %u %u %u %u at 0, 10 us, 100 us, "
	    "1 ms, 10 ms\n", seen & 1, (seen >> 1) & 1, (seen >> 2) & 1, (seen >> 3) & 1, (seen >> 4) & 1);
	wait_ms(200);
	say("nvt: 200 ms on: the panel's reset reads %u\n", gpio_get(PIN_PANEL_RESET));
	dsi_links_said("after the reset, the video still off");
	answered = follower_asked();

	if (!answered) {
		/* the panel off altogether, the stock order, its links idle */
		say("nvt: the panel off altogether, its links idle, for %u ms: its reset, enn, 5 ms, enp, avdd, vddio; the chip's reset low, "
		    "its bus and interrupt let go\n", panel_off_ms);
		gpio_output(PIN_PANEL_RESET, false, PULL_NONE, 8);
		gpio_output(PIN_PANEL_ENN, false, PULL_NONE, 8);
		wait_ms(5);
		gpio_output(PIN_PANEL_ENP, false, PULL_NONE, 8);
		avdd_set(0);
		gpio_output(PIN_RESET, false, PULL_NONE, 8);
		gpio_configure(PIN_SDA, 0, PULL_NONE, 2, false);
		gpio_configure(PIN_SCL, 0, PULL_NONE, 2, false);
		gpio_configure(PIN_INT, 0, PULL_NONE, 2, false);
		vddio = supply_on(PANEL_VDDIO, 1800, &vddio_at);
		if (vddio) {
			supply_off(PANEL_VDDIO, &vddio_at);
		}
		wait_ms(panel_off_ms);
		panel_lines_said("with the panel off, just before it comes on");

		/* on, the stock order */
		if (vddio) {
			(void)supply_on(PANEL_VDDIO, 1800, &vddio_at);
		}
		wait_ms(20);
		avdd_set(1);
		if (WIRED->io_supply != NULL) {
			(void)supply_on(WIRED->io_supply, IO_MILLIVOLTS, &io_supply_at);
		}
		if (WIRED->analog_supply != NULL) {
			(void)supply_on(WIRED->analog_supply, analog_mv, &analog_supply_at);
		}
		wait_ms(5);
		gpio_output(PIN_PANEL_ENP, true, PULL_NONE, 8);
		wait_ms(5);
		gpio_output(PIN_PANEL_ENN, true, PULL_NONE, 8);
		wait_ms(10);
		gpio_output(PIN_PANEL_RESET, true, PULL_NONE, 8);
		wait_ms(10);
		seen = panel_reset_pulse();
		say("nvt: the panel on again (vddio, 20 ms, avdd, the chip's rails, enp, 5 ms, enn, 10 ms, its reset high 10 ms, low 10 ms, "
		    "high): the line reads %u %u %u %u %u at 0, 10 us, 100 us, 1 ms, 10 ms\n", seen & 1, (seen >> 1) & 1,
		    (seen >> 2) & 1, (seen >> 3) & 1, (seen >> 4) & 1);
		wait_ms(200);
		panel_lines_said("200 ms after it");
		dsi_links_said("then, the video still off");
		(void)follower_asked();
	}

	/* everything as found */
	dsi_video(true);
	for (unsigned i = 0; i < 2; i++) {
		wr(GPIO_IO(bias[i]), found_io[i] & 2);
		wr(GPIO_CFG(bias[i]), found_cfg[i]);
	}
	avdd_set(-1);
	wr(GPIO_IO(PIN_PANEL_RESET), reset_io & 2);
	wr(GPIO_CFG(PIN_PANEL_RESET), reset_cfg);
	say("nvt: the links' video, the panel's reset, enp and enn, and its avdd as found; its vddio on; the chip's rails are "
	    "withdrawn at the end\n");
}
#endif /* HAKIOS_MMIO_TEST */

#ifndef HAKIOS_MMIO_TEST
/*
 * nvt_scan=15 (TEMPORARY, the Alldocube U880, 2026-12-04): can the kernel drive the panel's reset line at all?
 * In nvt_scan=11 to 14 gpio177, driven high by the kernel after it had been driven low, read 0 every time -- and the two
 * readings of 1 were both with the pin's own pull-up on, against a pull-down that is on the net when the kernel lets the
 * pin go (nvt_scan=13). Which is one of two things: the pin drives, and something clamps the line once the panel has seen
 * a reset; or the pin does not drive at all here, the 1s were the pull-up's, and no reset of the panel has ever been made
 * by this driver. Told apart by driving against the pin's own pull: an output high with the pin pulled down reads 1 where
 * the pin drives, 0 where it does not; an output low with the pin pulled up reads 0 where it drives, 1 where it does not.
 */
static void
reset_pin_probed(void)
{
	static const uint32_t waits[] = { 0, 10, 990, 9000, 180000 };
	uint32_t cfg = rd(GPIO_CFG(PIN_PANEL_RESET)), io = rd(GPIO_IO(PIN_PANEL_RESET));
	unsigned seen;

	say("nvt: the panel's reset pin (gpio%u) as found: cfg %08x (function %u, pull %u, %u mA, %s), io %08x\n", PIN_PANEL_RESET, cfg,
	    (cfg >> 2) & 15, cfg & 3, (((cfg >> 6) & 7) + 1) * 2, (cfg & CFG_OUTPUT) ? "output" : "input", io);
	gpio_output(PIN_PANEL_RESET, true, PULL_DOWN, 8);
	spin_us(10);
	say("nvt: driven high against the pin's own pull-down (8 mA): reads %u\n", gpio_get(PIN_PANEL_RESET));
	gpio_output(PIN_PANEL_RESET, true, PULL_NONE, 16);
	spin_us(10);
	say("nvt: driven high with no pull (16 mA): reads %u\n", gpio_get(PIN_PANEL_RESET));
	gpio_output(PIN_PANEL_RESET, false, PULL_UP, 8);
	spin_us(10);
	say("nvt: driven low against the pin's own pull-up (8 mA): reads %u\n", gpio_get(PIN_PANEL_RESET));
	wait_ms(10);
	gpio_output(PIN_PANEL_RESET, true, PULL_UP, 8);
	for (unsigned i = 0; i < 5; i++) {
		spin_us(waits[i]);
		seen = i == 0 ? (unsigned)gpio_get(PIN_PANEL_RESET) : seen | (unsigned)gpio_get(PIN_PANEL_RESET) << i;
	}
	say("nvt: driven high again with the pin's own pull-up, 10 ms after the low: reads %u %u %u %u %u at 0, 10 us, 1 ms, 10 ms, "
	    "200 ms\n", seen & 1, (seen >> 1) & 1, (seen >> 2) & 1, (seen >> 3) & 1, (seen >> 4) & 1);
	wr(GPIO_IO(PIN_PANEL_RESET), io & 2);
	wr(GPIO_CFG(PIN_PANEL_RESET), cfg);
	spin_us(10);
	say("nvt: as found again: reads %u; then the chip asked as the panel's follower\n", gpio_get(PIN_PANEL_RESET));
	(void)follower_asked();
	wr(GPIO_IO(PIN_PANEL_RESET), io & 2);
	wr(GPIO_CFG(PIN_PANEL_RESET), cfg);
}
#endif /* HAKIOS_MMIO_TEST */

#ifndef HAKIOS_MMIO_TEST
/*
 * nvt_scan=17 (TEMPORARY, the Alldocube U880, 2026-12-04): the links' command engines read, and what XBL left in the
 * buffer it sent its commands from -- for the panel's re-initialisation from here. This generation's registers are four
 * bytes past mainline's register database, and the stock driver's own kickoff writes 0x3c, 0x50, 0x48, 0x4c and 0x90.
 * Nothing is written. Then the chip asked as the panel's follower (nvt_scan=16's).
 */
static void
dsi_peeked(void)
{
	static const uint32_t offsets[] = { 0x03c, 0x040, 0x044, 0x048, 0x04c, 0x050, 0x054, 0x058, 0x084, 0x088, 0x08c,
		                         0x090, 0x094, 0x0a8, 0x0cc, 0x110, 0x114, 0x120, 0x1b8, 0x1cc, 0x1f4 };

	dsi_links_map();
	for (unsigned i = 0; i < 2; i++) {
		uint32_t base;

		if (dsi_at[i] == 0) {
			say("nvt: dsi%u: not mapped\n", i);
			continue;
		}
		say("nvt: dsi%u's command engine: %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x\n", i,
		    offsets[0], rd(dsi_at[i] + offsets[0]), offsets[1], rd(dsi_at[i] + offsets[1]), offsets[2], rd(dsi_at[i] + offsets[2]),
		    offsets[3], rd(dsi_at[i] + offsets[3]), offsets[4], rd(dsi_at[i] + offsets[4]), offsets[5], rd(dsi_at[i] + offsets[5]),
		    offsets[6], rd(dsi_at[i] + offsets[6]));
		say("nvt: dsi%u:                  %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x\n", i,
		    offsets[7], rd(dsi_at[i] + offsets[7]), offsets[8], rd(dsi_at[i] + offsets[8]), offsets[9], rd(dsi_at[i] + offsets[9]),
		    offsets[10], rd(dsi_at[i] + offsets[10]), offsets[11], rd(dsi_at[i] + offsets[11]), offsets[12], rd(dsi_at[i] + offsets[12]),
		    offsets[13], rd(dsi_at[i] + offsets[13]));
		say("nvt: dsi%u:                  %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x | %03x %08x\n", i,
		    offsets[14], rd(dsi_at[i] + offsets[14]), offsets[15], rd(dsi_at[i] + offsets[15]), offsets[16], rd(dsi_at[i] + offsets[16]),
		    offsets[17], rd(dsi_at[i] + offsets[17]), offsets[18], rd(dsi_at[i] + offsets[18]), offsets[19], rd(dsi_at[i] + offsets[19]),
		    offsets[20], rd(dsi_at[i] + offsets[20]));
		/* what the buffer the boot loader sent from holds: memory, read through a mapping of devices (nothing is written) */
		base = rd(dsi_at[i] + 0x048);
		if (base >= 0x80000000u && base < 0xc0000000u && (base & 3) == 0) {
			vm_offset_t buffer = ml_io_map(base, 0x100);

			if (buffer != 0) {
				say("nvt: dsi%u: the buffer at %08x, its first 16 words: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x "
				    "%08x %08x %08x %08x\n", i, base, rd(buffer), rd(buffer + 4), rd(buffer + 8), rd(buffer + 12), rd(buffer + 16),
				    rd(buffer + 20), rd(buffer + 24), rd(buffer + 28), rd(buffer + 32), rd(buffer + 36), rd(buffer + 40),
				    rd(buffer + 44), rd(buffer + 48), rd(buffer + 52), rd(buffer + 56), rd(buffer + 60));
			}
		} else {
			say("nvt: dsi%u: the buffer's address %08x is not looked at\n", i, base);
		}
	}
	(void)follower_asked();
}
#endif /* HAKIOS_MMIO_TEST */

#ifndef HAKIOS_MMIO_TEST
#include <mach/vm_param.h>
#include <vm/memory_types.h>           /* VM_WIMG_WCOMB: the engine's buffer, seen uncached */
#include "cache.h"                     /* hakios_barrier(): the packet is the engine's to read */

/*
 * The panel re-initialised from here (the Alldocube U880, 2026-12-05), the mainline port's way: its panel driver's
 * u880_prepare (panel-alldocube-u880.c), its DSI host's command path (dsi_host.c: msm_dsi_host_xfer_prepare,
 * msm_dsi_host_cmd_xfer_commit, msm_dsi_host_xfer_restore), and its order at enable -- the panel's init, then the display
 * controller's interfaces, then the links' video. The stock kernel's init is the same one (the stock device tree's
 * qcom,mdss-dsi-on-command of this tablet's panel, in low power).
 *
 * The registers are mainline's register database (drivers/gpu/drm/msm/generated/dsi.xml.h) four bytes on -- 0x04 is
 * DSI_CTRL, 0x11c CLK_CTRL -- as the stock driver writes them and the port's io_offset has it.
 *
 * The engine's buffer takes an address of 32 bits (DMA_BASE), and the kernel sits above 4 GB here (the loader puts it at
 * 0x8c3004000): the buffer is a page of the loader's low DMA memory (boot-args lowdma=, lowdma_mb=), seen through an
 * uncached window and written a word at a time. Until 2026-12-05 the packet was the kernel's own and its address was cut
 * to 32 bits: the engine read what lay at 0xc3xxxxxx, in the payload's area. The engines left "busy" and the black panel of
 * nvt_scan=18 to 27 were that.
 */
#define DSI_RDBK_DATA(n)        (0x06cu + 4u * (n))      /* what the panel read back is shifted into: its type in the top byte */
#define DSI_CMD_DMA_CTRL        0x03cu
#define DSI_DMA_BASE            0x048u
#define DSI_DMA_LEN             0x04cu
#define DSI_TRIG_DMA            0x090u
#define DSI_INTR_CTRL           0x110u
#define DSI_RESET               0x118u
#define DSI_RDBK_DATA_CTRL      0x1d4u

#define DSI_ENABLE              0x001u   /* CTRL: the controller on */
#define DSI_VIDEO_MODE          0x002u   /* ... in video mode */
#define DSI_COMMAND_MODE        0x004u   /* ... its command engine the one that sends */
#define DSI_LANES               0x070u   /* three lanes on: a C-PHY trio */
#define DSI_VIDEO_ENGINE_BUSY   0x008u   /* STATUS0: a frame's video on its way */
#define DSI_ENGINE_BUSY         0x003u   /* ... the command engine busy, its DMA busy */
#define DSI_DMA_LOW_POWER       0x04000000u   /* CMD_DMA_CTRL: the packet sent in low power */
#define DSI_IRQ_DMA_DONE        0x00000001u   /* INTR_CTRL: a packet sent (latched whatever its mask) */
#define DSI_IRQ_VIDEO_DONE      0x00010000u   /* ... a frame's video sent */
#define DSI_CLOCKS_ON           0x0000003fu   /* CLK_CTRL: the six the controller runs on */
#define DSI_RDBK_CLEAR          0x00000001u   /* RDBK_DATA_CTRL: what was read back is dropped */
#define DSI_XFER_WAIT_US        200000u  /* the port's: a packet that is not done by then is lost */
#define PHY_CTRL_0               0x024u   /* the PHY's: [4:0] its lanes on */
#define PHY_CLK_CFG0             0x010u
#define PHY_CLK_CFG1             0x014u   /* ... [4] CLK_EN_SEL */
#define PHY_RBUF_CTRL            0x01cu   /* CMN_RBUF_CTRL: the resync FIFO between the controller's byte clock and the PHY */
/* DISPCC's branches and sources of the two links (dispcc-sm8550.c) and of the display controller's core: looked at */
#define DISPCC_BASE              (hakios_board()->clocks.dispcc)   /* the SoC file's clocks { } (0: not said, nothing read) */
#define DISPCC_BYTE0_RCG         0x08108u
#define DISPCC_BYTE0_CBCR        0x08028u
#define DISPCC_PCLK0_RCG         0x080a8u
#define DISPCC_PCLK0_CBCR        0x08004u
#define DISPCC_ESC0_RCG          0x08140u
#define DISPCC_ESC0_CBCR         0x08038u
#define DISPCC_BYTE1_RCG         0x08124u
#define DISPCC_BYTE1_CBCR        0x08030u
#define DISPCC_PCLK1_RCG         0x080c0u
#define DISPCC_PCLK1_CBCR        0x08008u
#define DISPCC_ESC1_RCG          0x08158u
#define DISPCC_ESC1_CBCR         0x0803cu
#define DISPCC_MDP_RCG           0x080d8u
#define DISPCC_MDP_CBCR          0x0800cu

/*
 * The controller's video path, as it was found: the registers mainline's dsi_timing_setup and dsi_ctrl_enable write (its
 * register database, four bytes on), kept because a soft reset of the controller may not keep them all -- and what the
 * video engine needs to take the lanes out of stop is among them (run 9 of 2026-12-05: the PHYs as found, the lanes in
 * stop).
 */
static const uint32_t video_offsets[] = { 0x010, 0x020, 0x024, 0x028, 0x02c, 0x030, 0x034, 0x038, 0x084, 0x0b0, 0x0ac, 0x0b8,
	                                  0x0bc, 0x0c4, 0x0cc, 0x180, 0x2a0, 0x2d8 };
#define VIDEO_WORDS              (sizeof video_offsets / sizeof video_offsets[0])
static const char *const video_names[] = { "vid cfg0", "vid cfg1", "active h", "active v", "total", "active hsync",
	                                   "active vsync h", "active vsync v", "trig", "lane swap", "lane ctrl", "lp timer",
	                                   "hs timer", "clkout", "eot", "t_clk_pre", "compression", "cphy" };
static uint32_t video_found[2][VIDEO_WORDS];

/* one line of them; false: the last packet's */
static void
video_said(unsigned link, const char *when)
{
	vm_offset_t at = dsi_at[link];

	say("nvt: dsi%u %s: vid cfg %08x %08x, active %08x %08x, total %08x, hsync %08x, vsync %08x %08x, trig %08x, lane swap %08x, "
	    "lane ctrl %08x, lp timer %08x, hs timer %08x, clkout %08x, eot %08x, t_clk_pre %08x, compression %08x, cphy %08x\n", link,
	    when, rd(at + video_offsets[0]), rd(at + video_offsets[1]), rd(at + video_offsets[2]), rd(at + video_offsets[3]),
	    rd(at + video_offsets[4]), rd(at + video_offsets[5]), rd(at + video_offsets[6]), rd(at + video_offsets[7]),
	    rd(at + video_offsets[8]), rd(at + video_offsets[9]), rd(at + video_offsets[10]), rd(at + video_offsets[11]),
	    rd(at + video_offsets[12]), rd(at + video_offsets[13]), rd(at + video_offsets[14]), rd(at + video_offsets[15]),
	    rd(at + video_offsets[16]), rd(at + video_offsets[17]));
}

/* the video path's registers as found again, where the reset left another value: how many were written, said */
static void
video_put_back(unsigned link, const char *after)
{
	unsigned changed = 0;
	uint32_t now[VIDEO_WORDS];

	for (unsigned i = 0; i < VIDEO_WORDS; i++) {
		now[i] = rd(dsi_at[link] + video_offsets[i]);
		if (now[i] != video_found[link][i] && changed < 6) {
			say("nvt: dsi%u: %s %s: as found %08x, now %08x\n", link, video_names[i], after, video_found[link][i], now[i]);
		}
		changed += now[i] != video_found[link][i];
	}
	if (changed == 0) {
		return;
	}
	for (unsigned i = 0; i < VIDEO_WORDS; i++) {
		if (now[i] != video_found[link][i]) {
			wr(dsi_at[link] + video_offsets[i], video_found[link][i]);
		}
	}
	hakios_barrier();
	say("nvt: dsi%u: %s the reset: %u of the video path's registers not as found: written back\n", link, after, changed);
}

static void
dispcc_clocks_said(const char *when)
{
	vm_offset_t d;

	if (DISPCC_BASE == 0) {
		return;
	}
	d = ml_io_map(DISPCC_BASE, 0x10000);
	if (d == 0) {
		return;
	}
	say("nvt: dispcc %s: byte0 %08x %08x, pclk0 %08x %08x, esc0 %08x %08x; byte1 %08x %08x, pclk1 %08x %08x, esc1 %08x %08x; "
	    "mdp %08x %08x (source, branch)\n", when, rd(d + DISPCC_BYTE0_RCG), rd(d + DISPCC_BYTE0_CBCR),
	    rd(d + DISPCC_PCLK0_RCG), rd(d + DISPCC_PCLK0_CBCR), rd(d + DISPCC_ESC0_RCG), rd(d + DISPCC_ESC0_CBCR),
	    rd(d + DISPCC_BYTE1_RCG), rd(d + DISPCC_BYTE1_CBCR), rd(d + DISPCC_PCLK1_RCG), rd(d + DISPCC_PCLK1_CBCR),
	    rd(d + DISPCC_ESC1_RCG), rd(d + DISPCC_ESC1_CBCR), rd(d + DISPCC_MDP_RCG), rd(d + DISPCC_MDP_CBCR));
}
#define PHY_LANE_CTRL0           0x0a0u
#define PHY_LANE_CTRL1           0x0a4u
#define PHY_STATUS               0x140u
#define PHY_LANE_REQUEST         0x0acu   /* CMN_LANE_CTRL3: the lanes asked for (the vendor's way out of a FIFO overflow) */
#define PHY_LANE_READY           0x14cu   /* CMN_LANE_STATUS1: ... and ready when all of them read 1 */
#define PHY_LANES                0x1fu
#define INTF_TIMING_ENGINE_EN   0x000u
#define INTF_FRAME_COUNT        0x0acu
#define INTF_LINE_COUNT         0x0b0u

static volatile uint32_t *dsi_words;    /* the engine's buffer below 4 GB, an uncached window: written a word at a time */
static uint32_t dsi_buffer_pa;
static vm_offset_t intf_at[2];          /* the display controller's interfaces 1 and 2: the master, which feeds link 0, and the slave, link 1 */

/*
 * nvt_scan=28 (the Alldocube U880, 2026-12-05): a look at the display's clocks before a register of its links is read --
 * DISPCC's mdss_ahb branch (the bus clock of the display block's registers: dispcc-sm8550.c, 0x80a4) and the switches of
 * the MDSS power domains (0x9000 and 0xb000 there); nothing is written. (DISPCC is where the SoC file's clocks { } says,
 * the stock tree's clock-controller@af00000; the port's compatible is sm8650's: the offsets are that driver's neighbour's, and
 * what is read is a look, not something relied on.)
 *
 * The first six runs of nvt_scan=28 ended in the kernel's panic, a synchronous external abort, on the first read "of a DSI
 * register" -- which was of physical address 0: the board table carried no address of the controller for a board whose light
 * is an LPG's (tools/boards.py gave it to the DCS light's row alone). The address is said in the log now, and nothing is
 * read where there is none.
 */
#define DISPCC_MDSS_AHB_CBCR     0x080a4u
#define DISPCC_MDSS_GDSCR        0x09000u
#define DISPCC_MDSS_INT2_GDSCR   0x0b000u

static void
display_clocks_said(void)
{
	vm_offset_t dispcc;
	uint32_t branch;

	if (DISPCC_BASE == 0) {
		say("nvt: dispcc: the SoC file does not say where the display's clock controller is: nothing read there\n");
		return;
	}
	dispcc = ml_io_map(DISPCC_BASE, 0x10000);
	if (dispcc == 0) {
		say("nvt: dispcc: not mapped\n");
		return;
	}
	branch = rd(dispcc + DISPCC_MDSS_AHB_CBCR);
	say("nvt: dispcc: mdss_ahb %08x%s, the mdss power domain %08x, its second interface's %08x\n", branch, branch & 1 ? "" :
	    " (off)", rd(dispcc + DISPCC_MDSS_GDSCR), rd(dispcc + DISPCC_MDSS_INT2_GDSCR));
}

/*
 * nvt_scan=28: the controllers' CTRL after each step before the init, said -- the first three runs of it (2026-12-05)
 * ended in the kernel's panic, a synchronous external abort, on the first read of the controller after the interfaces
 * were mapped and the engine's buffer taken; which step brings that about, these lines say.
 */
static void
dsi_ctrl_said(const char *after)
{
	say("nvt: dsi0's ctrl %08x, dsi1's ctrl %08x: %s\n", dsi_at[0] != 0 ? rd(dsi_at[0] + DSI_CTRL) : 0,
	    dsi_at[1] != 0 ? rd(dsi_at[1] + DSI_CTRL) : 0, after);
}

/* a page of the loader's low DMA memory for the engine's buffer (once); false: there is none, said */
static bool
dsi_buffer_taken(void)
{
	uint64_t lowdma = 0, at;
	uint32_t megabytes = 0;

	if (dsi_words != NULL) {
		return true;
	}
	(void)PE_parse_boot_argn("lowdma", &lowdma, sizeof(lowdma));
	(void)PE_parse_boot_argn("lowdma_mb", &megabytes, sizeof(megabytes));
	if (lowdma == 0 || megabytes == 0 || (uint64_t)megabytes << 20 < 2 * PAGE_SIZE) {
		say("nvt: the DSI engine's buffer: none to take -- the loader gave no low DMA memory (boot-args lowdma=, lowdma_mb=)\n");
		return false;
	}
	/* the last page of it: what is handed out from the front is left to whoever takes megabytes */
	at = (lowdma + ((uint64_t)megabytes << 20) - PAGE_SIZE) & ~(uint64_t)PAGE_MASK;
	if (at < lowdma || at + PAGE_SIZE > 0x100000000ull) {
		say("nvt: the DSI engine's buffer: the low DMA memory at %#llx (%u MB) has no whole page below 4 GB at its end\n", lowdma,
		    megabytes);
		return false;
	}
	/*
	 * (Through VM_WIMG_IO, device memory strongly ordered: not VM_WIMG_WCOMB, which this kernel maps outside its own
	 * memory as "posted" writes -- an error of which comes out at a later access, not at the write.)
	 */
	dsi_words = (volatile uint32_t *)ml_io_map_unmappable((vm_offset_t)at, PAGE_SIZE, VM_WIMG_IO);
	if (dsi_words == NULL) {
		say("nvt: the DSI engine's buffer: the low DMA memory's last page, at %#llx, cannot be mapped\n", at);
		return false;
	}
	dsi_buffer_pa = (uint32_t)at;
	dsi_ctrl_said("after the engine's buffer was mapped (nothing written to it yet)");
	dsi_words[0] = 0x13579bdfu;
	dsi_words[1] = 0x2468ace0u;
	hakios_barrier();
	dsi_ctrl_said("after two words were written to it");
	say("nvt: the DSI engine's buffer: the last page of the loader's low DMA memory (%#llx, %u MB) at %08x, through an uncached "
	    "window; two words written and read back %08x %08x\n", lowdma, megabytes, dsi_buffer_pa, dsi_words[1], dsi_words[0]);
	return dsi_words[0] == 0x13579bdfu && dsi_words[1] == 0x2468ace0u;
}

static bool dsi_low_power = true;       /* nvt_dsi_hs=1: in high speed (the stock and the port send the init in low power) */
static bool dsi_reset_links;            /* nvt_dsi_reset=1: the controllers soft-reset once the interfaces are stopped */
static bool dsi_reads = true;           /* nvt_dsi_read=0: the panel's 0x0a not read (the stock's check of a panel that shows) */
static bool dsi_lanes_asked;            /* nvt_dsi_lane=1: the PHYs' lanes asked for again once the interfaces are stopped */
static uint32_t dsi_video_ctrl;         /* nvt_dsi_video_ctrl=N: CTRL with the video on, N (else as found) */
static unsigned dsi_sent, dsi_lost, dsi_first_lost, dsi_longest_us;     /* the packets: sent, lost, the first lost (1 on), the longest wait */
static unsigned dsi_waited_us;          /* the last packet: how long its done took */
#define DSI_WAITED_MOST          80
static unsigned dsi_waits[DSI_WAITED_MOST];   /* nvt_scan=28: each packet's wait, for a look at the whole of the init */
static unsigned dsi_traced;             /* so many packets more, each said */

/*
 * In video mode the engine sends a packet in a line's blanking, as the port's does (dsi_wait4video_eng_busy): a frame's
 * video that is on its way waited to its end, then 2 ms.
 */
static void
dsi_frame_end(unsigned link)
{
	vm_offset_t at = dsi_at[link];
	unsigned waited;

	if (!(rd(at + DSI_CTRL) & DSI_VIDEO_MODE) || !(rd(at + DSI_STATUS0) & DSI_VIDEO_ENGINE_BUSY)) {
		return;
	}
	wr(at + DSI_INTR_CTRL, rd(at + DSI_INTR_CTRL));        /* what is latched is acknowledged: written back */
	for (waited = 0; waited < DSI_XFER_WAIT_US && !(rd(at + DSI_INTR_CTRL) & DSI_IRQ_VIDEO_DONE); waited += 20) {
		spin_us(20);
	}
	spin_us(2000);
}

/*
 * One packet to one link, the port's command path (dsi_cmd_dma_add, dsi_cmd_dma_tx, msm_dsi_host_xfer_prepare and
 * _restore): the packet in the engine's buffer as [word count low or the first parameter, word count high or the second,
 * the type, 0x80 with 0x40 for a long one and 0x20 for a read], the payload after it, 0xff to a multiple of four; the
 * controller on and in command mode around the packet and as it was after it; done when its interrupt is latched.
 * False: it was not done in time (said).
 */
static bool
dsi_xfer(unsigned link, uint8_t type, const uint8_t *payload, unsigned len, bool read)
{
	vm_offset_t at = dsi_at[link];
	bool long_packet = type == 0x39 || type == 0x29 || type == 0x0a;     /* DCS long write, generic long write, a PPS */
	unsigned total = (4 + (long_packet ? len : 0) + 3) & ~3u, waited;
	uint32_t words[(4 + 128 + 3) / 4], dma_ctrl, ctrl;
	uint8_t *bytes = (uint8_t *)words;   /* laid out in the kernel's memory first: the window's is written a word at a time */
	bool done;

	if (at == 0 || dsi_words == NULL || len > sizeof words - 4 || (long_packet && len > 0xffff)) {
		return false;
	}
	memset(words, 0xff, total);
	bytes[0] = long_packet ? (uint8_t)len : (len > 0 ? payload[0] : 0);
	bytes[1] = long_packet ? (uint8_t)(len >> 8) : (len > 1 ? payload[1] : 0);
	bytes[2] = type;
	bytes[3] = (uint8_t)(0x80 | (long_packet ? 0x40 : 0) | (read ? 0x20 : 0));
	if (long_packet) {
		memcpy(bytes + 4, payload, len);
	}
	for (unsigned i = 0; i < total / 4; i++) {
		dsi_words[i] = words[i];
	}
	hakios_barrier();

	/* xfer_prepare: high speed when it is not low power; the controller on, in command mode, around the packet */
	dma_ctrl = rd(at + DSI_CMD_DMA_CTRL);
	ctrl = rd(at + DSI_CTRL);
	if (!dsi_low_power) {
		wr(at + DSI_CMD_DMA_CTRL, dma_ctrl & ~DSI_DMA_LOW_POWER);
	}
	wr(at + DSI_CTRL, ctrl | DSI_COMMAND_MODE | DSI_ENABLE);
	/* what is latched is acknowledged (written back; the masks as they are), and seen clear before the packet goes: once the
	 * clear had not gone through when the packet was read as done at once, its lane still busy (runs 10 and 17 of 2026-12-05) */
	for (waited = 0; waited < 100 && (rd(at + DSI_INTR_CTRL) & DSI_IRQ_DMA_DONE); waited++) {
		wr(at + DSI_INTR_CTRL, rd(at + DSI_INTR_CTRL));
		hakios_barrier();
		spin_us(1);
	}
	dsi_frame_end(link);

	/* the commit */
	wr(at + DSI_DMA_BASE, dsi_buffer_pa);
	wr(at + DSI_DMA_LEN, total);
	hakios_barrier();
	wr(at + DSI_TRIG_DMA, 1);
	hakios_barrier();
	for (waited = 0; waited < DSI_XFER_WAIT_US && !(rd(at + DSI_INTR_CTRL) & DSI_IRQ_DMA_DONE); waited += 10) {
		spin_us(10);
	}
	done = waited < DSI_XFER_WAIT_US;
	for (unsigned more = 0; more < DSI_XFER_WAIT_US && (rd(at + DSI_STATUS0) & DSI_ENGINE_BUSY); more += 10) {
		spin_us(10);                                   /* ... and the engine idle: the packet is out of the controller */
		waited += 10;
	}
	dsi_waited_us = waited;
	if (dsi_sent < DSI_WAITED_MOST) {
		dsi_waits[dsi_sent] = waited;                 /* (nvt_scan=28: every packet's, said at the end) */
	}

	/* xfer_restore */
	wr(at + DSI_INTR_CTRL, rd(at + DSI_INTR_CTRL));
	wr(at + DSI_CTRL, ctrl);
	if (!dsi_low_power) {
		wr(at + DSI_CMD_DMA_CTRL, dma_ctrl);
	}

	dsi_sent++;
	if (waited > dsi_longest_us) {
		dsi_longest_us = waited;
	}
	if (dsi_traced != 0) {
		dsi_traced--;
		say("nvt: dsi%u: the packet %u (type %02x, %u bytes%s) %s after %u us; the engine %s, lane status %08x\n", link, dsi_sent,
		    type, len, read ? ", a read" : "", done ? "done" : "NOT DONE", waited, (rd(at + DSI_STATUS0) & DSI_ENGINE_BUSY) ?
		    "busy" : "idle", rd(at + DSI_LANE_STATUS));
	}
	if (!done) {
		dsi_lost++;
		if (dsi_first_lost == 0) {
			dsi_first_lost = dsi_sent;
		}
		if (dsi_lost <= 4) {
			say("nvt: dsi%u: the packet %u (type %02x, %u bytes) not done in %u us: ctrl %08x, status %08x, intr %08x, lane status %08x, "
			    "fifo %08x, dma ctrl %08x\n", link, dsi_sent, type, len, waited, rd(at + DSI_CTRL), rd(at + DSI_STATUS0),
			    rd(at + DSI_INTR_CTRL), rd(at + DSI_LANE_STATUS), rd(at + DSI_FIFO_STATUS), rd(at + DSI_CMD_DMA_CTRL));
		}
	}
	return done;
}

/*
 * One register of the panel read over its link, as the port's msm_dsi_host_cmd_rx has a one-byte answer: the largest
 * answer asked for (0x37), what was read back before dropped, the request (a DCS read, 0x06, with the read flag), then the
 * first word read back: its top byte the answer's type (Linux's MIPI_DSI_RX_DCS_SHORT_READ_RESPONSE_1BYTE is 0x21, of two bytes 0x22; the
 * generic ones 0x11 and 0x12), the next the byte. Said either way.
 */
static bool
dsi_read(unsigned link, uint8_t command, uint8_t *value, const char *when)
{
	static const uint8_t one_byte[2] = { 1, 0 };
	vm_offset_t at = dsi_at[link];
	uint32_t word, type;

	*value = 0;
	if (!dsi_xfer(link, 0x37, one_byte, sizeof one_byte, false)) {
		say("nvt: dsi%u: %s: 0x%02x not read: the largest answer could not be asked for\n", link, when, command);
		return false;
	}
	wr(at + DSI_RDBK_DATA_CTRL, DSI_RDBK_CLEAR);
	hakios_barrier();
	wr(at + DSI_RDBK_DATA_CTRL, 0);
	hakios_barrier();
	if (!dsi_xfer(link, 0x06, &command, 1, true)) {
		say("nvt: dsi%u: %s: 0x%02x not read: the request was lost\n", link, when, command);
		return false;
	}
	word = rd(at + DSI_RDBK_DATA(0));
	type = word >> 24;
	*value = (uint8_t)(word >> 16);
	say("nvt: dsi%u: %s: 0x%02x read: the word read back %08x -- the answer %02x, of type %02x (%s)\n", link, when, command, word,
	    *value, type, type == 0x21 ? "a DCS answer of one byte" : type == 0x22 ? "a DCS answer of two bytes" : type == 0x1c ?
	    "a DCS answer, long" : type == 0x02 ? "an acknowledge and an error report" : type == 0x11 || type == 0x12 || type == 0x1a ?
	    "a generic answer" : "no answer");
	return type == 0x21 || type == 0x22 || type == 0x1c;      /* Linux's MIPI_DSI_RX_DCS_*: what mipi_dsi_device_transfer takes */
}

/*
 * Up to four bytes of the panel read over its link, as the port's debug reads have them (mipi_dsi_dcs_read of up to four:
 * the largest answer asked for as that, the request, then what was read back): the answer's type and bytes said, "raw" the
 * two words read back as they are. Linux's types: 0x21 a DCS answer of one byte, 0x22 of two, 0x1c a long one (its count
 * in the next two bytes, the data from the fourth); 0x02 an acknowledge and an error report.
 */
static bool
dsi_read_bytes(unsigned link, uint8_t command, unsigned count, const char *when)
{
	static const uint8_t sizes[5][2] = { { 0, 0 }, { 1, 0 }, { 2, 0 }, { 3, 0 }, { 4, 0 } };
	vm_offset_t at = dsi_at[link];
	uint32_t word, next, type;
	uint8_t bytes[4];
	unsigned have = 0;

	if (count < 1 || count > 4) {
		return false;
	}
	if (!dsi_xfer(link, 0x37, sizes[count], 2, false)) {
		say("nvt: dsi%u: %s: 0x%02x not read: the largest answer could not be asked for\n", link, when, command);
		return false;
	}
	wr(at + DSI_RDBK_DATA_CTRL, DSI_RDBK_CLEAR);
	hakios_barrier();
	wr(at + DSI_RDBK_DATA_CTRL, 0);
	hakios_barrier();
	if (!dsi_xfer(link, 0x06, &command, 1, true)) {
		say("nvt: dsi%u: %s: 0x%02x not read: the request was lost\n", link, when, command);
		return false;
	}
	word = rd(at + DSI_RDBK_DATA(0));
	next = rd(at + DSI_RDBK_DATA(1));
	type = word >> 24;
	if (type == 0x21) {
		bytes[have++] = (uint8_t)(word >> 16);
	} else if (type == 0x22) {
		bytes[have++] = (uint8_t)(word >> 16);
		bytes[have++] = (uint8_t)(word >> 8);
	} else if (type == 0x1c) {
		unsigned n = (((word >> 16) & 0xff) << 8) | ((word >> 8) & 0xff);

		bytes[have++] = (uint8_t)word;
		bytes[have++] = (uint8_t)(next >> 24);
		bytes[have++] = (uint8_t)(next >> 16);
		bytes[have++] = (uint8_t)(next >> 8);
		if (n < have) {
			have = n;
		}
	}
	say("nvt: dsi%u: %s: 0x%02x = %02x %02x %02x %02x (%s; raw %08x %08x)\n", link, when, command, bytes[0], bytes[1],
	    bytes[2], bytes[3], type == 0x21 ? "one byte" : type == 0x22 ? "two bytes" : type == 0x1c ? "long" : type == 0x02 ?
	    "an acknowledge and an error report" : "no answer", word, next);
	return type == 0x21 || type == 0x22 || type == 0x1c;
}

/*
 * What the panel says of itself on a link, one line: the DCS registers a DCS read reaches, which the stock init writes or
 * which say how the IC stands (0x0a display mode, 0x0b power mode, 0x0c mirror and flip, 0x0d inversion, 0x0e pixel format,
 * 0x0f interface pixel format, 0x51 brightness, 0x52 brightness control, 0x53 CABC, 0x54/0x55 CABC's, 0x59, 0x6c, 0x6d,
 * 0x6f -- the last of what the stock table sets among those a DCS read reaches). Read before anything is touched (the boot
 * loader's init) and after this kernel's: where they differ, the two inits did not come to the same IC.
 */
static void
panel_registers_said(const char *when)
{
	static const uint8_t commands[] = { 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x51, 0x52, 0x53, 0x54, 0x55, 0x59, 0x6c, 0x6d, 0x6f };

	for (unsigned link = 0; link < 2; link++) {
		say("nvt: dsi%u: %s: what the panel says of itself\n", link, when);
		for (unsigned i = 0; i < sizeof commands / sizeof commands[0]; i++) {
			uint8_t bytes[4];
			(void)dsi_read_bytes(link, commands[i], i >= 6 && i <= 10 ? 2 : 1, when);
			(void)bytes;
		}
	}
}

/* one link's state, the registers that say how its init went */
static void
dsi_said(unsigned link, const char *when)
{
	vm_offset_t at = dsi_at[link];

	/*
	 * (Read here are only registers this file read before 2026-12-05. Among the first reads of 0x68, 0xb4 and 0xc0 --
	 * ACK_ERR_STATUS, DLN0_PHY_ERR and TIMEOUT_STATUS, which the port's error path reads (dsi_error) -- and four
	 * guesses of ours, the first two runs of nvt_scan=28 ended in the kernel's panic, a synchronous external abort:
	 * an address this generation does not decode answers so. Which of them, registers_probed() says, one at a time,
	 * at the run's end.)
	 */
	say("nvt: dsi%u %s: ctrl %08x, status %08x, lane status %08x (Android's, a picture showing: 00001f18), fifo %08x, intr %08x, "
	    "dma ctrl %08x, clocks %08x %08x\n", link, when, rd(at + DSI_CTRL), rd(at + DSI_STATUS0), rd(at + DSI_LANE_STATUS),
	    rd(at + DSI_FIFO_STATUS), rd(at + DSI_INTR_CTRL), rd(at + DSI_CMD_DMA_CTRL), rd(at + DSI_CLK_CTRL), rd(at + DSI_CLK_STATUS));
}

static void
intf_taken(void)
{
	if (intf_at[0] == 0) {
		for (unsigned i = 0; i < 2; i++) {
			intf_at[i] = ml_io_map(DPU_INTF1 + 0x1000u * i, 0x100);
		}
	}
}

/* the two PHYs, the registers that say whether their lanes are on and ready (mainline's 7 nm PHY map: no shift here) */
static void
phys_said(const char *when)
{
	for (unsigned i = 0; i < 2; i++) {
		vm_offset_t phy = ml_io_map(DSI_PHY(i), 0x200);

		if (phy == 0) {
			say("nvt: phy%u %s: not mapped\n", i, when);
			continue;
		}
		say("nvt: phy%u %s: ctrl0 %08x, lane ctrl %08x %08x, the lanes asked for %08x, ready %08x, status %08x, clk cfg %08x %08x, "
		    "resync fifo %08x\n", i, when, rd(phy + PHY_CTRL_0), rd(phy + PHY_LANE_CTRL0), rd(phy + PHY_LANE_CTRL1),
		    rd(phy + PHY_LANE_REQUEST), rd(phy + PHY_LANE_READY), rd(phy + PHY_STATUS), rd(phy + PHY_CLK_CFG0),
		    rd(phy + PHY_CLK_CFG1), rd(phy + PHY_RBUF_CTRL));
	}
}

/* a link whose video the lanes do not take: they stand in stop whenever looked at, and the video FIFO overflowed */
static bool
link_stuck(unsigned link)
{
	vm_offset_t at = dsi_at[link];
	unsigned stops = 0;

	for (unsigned i = 0; i < 3; i++) {
		stops += rd(at + DSI_LANE_STATUS) == PHY_LANES * 0x0101u;      /* 0x1f1f: every lane in stop */
		spin_us(1000);
	}
	return stops == 3 || (rd(at + DSI_FIFO_STATUS) & 0x1u) != 0;
}

static void
intf_said(const char *when)
{
	for (unsigned i = 0; i < 2; i++) {
		if (intf_at[i] == 0) {
			say("nvt: intf%u %s: not mapped\n", i + 1, when);
			continue;
		}
		say("nvt: intf%u %s: timing engine %u, line %u, frame %u\n", i + 1, when, rd(intf_at[i] + INTF_TIMING_ENGINE_EN) & 1,
		    rd(intf_at[i] + INTF_LINE_COUNT) & 0xffff, rd(intf_at[i] + INTF_FRAME_COUNT));
	}
}

/* the panel's 0x0a read on both links: 0x9c is a panel that shows (the stock kernel's esd check) */
static void
panel_status_read(const char *when)
{
	for (unsigned link = 0; link < 2; link++) {
		uint8_t value;

		(void)dsi_read(link, 0x0a, &value, when);
	}
}

/* both links, the interfaces and the PHYs, as they are */
static void
chain_said(const char *when)
{
	intf_said(when);
	dsi_said(0, when);
	dsi_said(1, when);
	phys_said(when);
}

/*
 * nvt_scan=29 (TEMPORARY, the Alldocube U880, 2026-12-05): the links' video stopped and started again, the panel left as
 * the boot loader initialised it -- nothing of the panel's touched, no command sent -- to tell whether it is the restart
 * the lanes do not take, or what the panel's re-initialisation leaves (nvt_scan=28, runs 8 to 11: every register as found,
 * the lanes in stop, their HS FIFOs full). nvt_video_restart=N says what is restarted:
 *   1  the display controller's interfaces alone (their timing engines off, 20 ms, on again: the slave's, the master's)
 *   2  the links' video alone (the video's bit off in the controllers, 20 ms, on again; the interfaces never stopped)
 *   3  both, the interfaces first, as nvt_scan=28 has them
 *   4  as 3, with the controllers soft-reset while their video is off, as nvt_scan=28 has them
 */
static uint32_t restart_kind = 1;       /* nvt_video_restart=N */

static void
video_restarted(void)
{
	static const char *const kinds[] = { "nothing", "the interfaces alone", "the links' video alone", "the links' video and the interfaces",
	                                     "the links' video, the controllers soft-reset, and the interfaces" };
	uint32_t found[2];
	unsigned waited;

	if (DSI_LINK(0) == 0 || DPU_INTF1 == 0) {
		say("nvt: the video is left as it is: the SoC file does not say where the links are\n");
		return;
	}
	dsi_links_map();
	intf_taken();
	(void)dsi_buffer_taken();
	for (unsigned i = 0; i < 2; i++) {
		if (dsi_at[i] == 0 || intf_at[i] == 0) {
			say("nvt: the video is left as it is: dsi%u or intf%u could not be mapped\n", i, i + 1);
			return;
		}
		found[i] = rd(dsi_at[i] + DSI_CTRL);
		for (unsigned k = 0; k < VIDEO_WORDS; k++) {
			video_found[i][k] = rd(dsi_at[i] + video_offsets[k]);
		}
	}
	if (restart_kind >= sizeof kinds / sizeof kinds[0]) {
		restart_kind = 1;
	}
	say("nvt: the links' video restarted, %s; the panel as the boot loader left it, nothing sent to it\n", kinds[restart_kind]);
	chain_said("as found (the picture is the boot loader's)");
	dispcc_clocks_said("as found");
	if (dsi_reads) {
		panel_status_read("before anything is touched");
	}
	for (unsigned i = 0; i < 2; i++) {
		wr(dsi_at[i] + DSI_FIFO_STATUS, rd(dsi_at[i] + DSI_FIFO_STATUS));      /* what was latched is acknowledged: from here on is new */
		wr(dsi_at[i] + DSI_INTR_CTRL, rd(dsi_at[i] + DSI_INTR_CTRL));
	}
	switch (restart_kind) {
	case 1:
		wr(intf_at[1] + INTF_TIMING_ENGINE_EN, 0);
		wr(intf_at[0] + INTF_TIMING_ENGINE_EN, 0);
		wait_ms(20);
		chain_said("the interfaces stopped, 20 ms on");
		wr(intf_at[1] + INTF_TIMING_ENGINE_EN, 1);
		wr(intf_at[0] + INTF_TIMING_ENGINE_EN, 1);
		break;
	case 2:
		for (unsigned i = 0; i < 2; i++) {
			wr(dsi_at[i] + DSI_CTRL, found[i] & ~DSI_VIDEO_MODE);
		}
		wait_ms(20);
		chain_said("the links' video off, the interfaces still on, 20 ms on");
		for (unsigned i = 0; i < 2; i++) {
			wr(dsi_at[i] + DSI_CTRL, found[i]);
		}
		break;
	default:
		wr(intf_at[1] + INTF_TIMING_ENGINE_EN, 0);
		wr(intf_at[0] + INTF_TIMING_ENGINE_EN, 0);
		for (unsigned i = 0; i < 2; i++) {
			wr(dsi_at[i] + DSI_CTRL, found[i] & ~DSI_VIDEO_MODE);
			if (restart_kind == 4) {
				wr(dsi_at[i] + DSI_CLK_CTRL, rd(dsi_at[i] + DSI_CLK_CTRL) | DSI_CLOCKS_ON);
				wr(dsi_at[i] + DSI_RESET, 1);
				hakios_barrier();
				wr(dsi_at[i] + DSI_RESET, 0);
				hakios_barrier();
			}
		}
		wait_ms(20);
		chain_said("the interfaces stopped, the links' video off, 20 ms on");
		wr(intf_at[1] + INTF_TIMING_ENGINE_EN, 1);
		wr(intf_at[0] + INTF_TIMING_ENGINE_EN, 1);
		for (waited = 0; waited < 100000; waited += 50) {
			uint32_t line = rd(intf_at[0] + INTF_LINE_COUNT) & 0xffff;

			if (line > 120 && line < 2400) {
				break;
			}
			spin_us(50);
		}
		for (unsigned i = 0; i < 2; i++) {
			wr(dsi_at[i] + DSI_CTRL, found[i]);
		}
		break;
	}
	wait_ms(100);
	chain_said("the video restarted, 100 ms on");
	video_said(0, "the video restarted, 100 ms on");
	video_said(1, "the video restarted, 100 ms on");
	dispcc_clocks_said("the video restarted, 100 ms on");
	say("nvt: %s restarted, 100 ms on: the lanes of dsi0 %s, of dsi1 %s\n", kinds[restart_kind],
	    link_stuck(0) ? "IN STOP (the video does not go out)" : "carrying the video", link_stuck(1) ?
	    "IN STOP (the video does not go out)" : "carrying the video");
	if (dsi_reads) {
		panel_status_read("the video restarted");
	}
}

/*
 * The panel's init: the boot loader's own file for it (its display driver's Panel_U880_1600_2560_dsc.xml, taken from the
 * tablet's boot loader on 2026-12-02), which is also the stock kernel's qcom,mdss-dsi-on-command of
 * qcom,mdss_dsi_boe_144hz_U880_video -- the node qcom,dsi-default-panel names -- and the mainline port's panel driver's
 * sequence (panel-alldocube-u880.c: u880_prepare): the three agree byte for byte (checked of 2026-12-05, before this was
 * written). The file's way of it, made here as it is there:
 *   "FD 03"            the commands to DSI controller 0 and to controller 1, each on its own link (its display driver
 *                      keeps that as a mask, one bit a controller; the port's U880_DUAL_SEQ has the same, no broadcast)
 *   25 x "39 ..."      each a DCS long write, the two bytes' among them too (not the short write the port's mipi_dsi_
 *                      helpers make of those)
 *   "05 11", "FF 64"   sleep out, 100 ms (the five commands the port sends again here are not in the file: not made)
 *   "05 29"            display on
 * then the PPS (below), then the video. The ICs as the boot loader leaves them read 0x51 = 01 ff, 0x53 = 2c, 0x0f = c0,
 * as this writes (run 18 of 2026-12-05, read before anything was touched).
 *
 * What was sent here before, and why not again: a 535-byte table taken on 2026-12-04 for this panel's stock on-command --
 * 36 DCS long writes with F0 AA pages -- was the node above this one's in the stock device tree, the Visionox VTDR6130
 * reference panel's (1080 x 2400, an AMOLED's): read by a script that matched a property printed as bytes, and not the
 * U880's, which is printed as cells (264 bytes). Sent here it was taken by both ICs (they read 0x51 = 00 00, 0x53 = 20,
 * 0x0f = c1, 0x0a = 9e on link 0: what it writes) and the picture was garbled (runs 16 to 18 of 2026-12-05).
 */
static const struct { uint16_t len; uint8_t bytes[17]; } panel_init[] = {
	{ 2, { 0xff, 0xd0 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x00, 0x30 } },
	{ 2, { 0x09, 0xee } },
	{ 2, { 0x1c, 0x99 } },
	{ 2, { 0x1d, 0x09 } },
	{ 2, { 0xff, 0xf0 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x24, 0x02 } },
	{ 2, { 0xff, 0x2a } },
	{ 2, { 0xfb, 0x01 } },
	{ 3, { 0xbc, 0x33, 0x03 } },
	{ 2, { 0xff, 0x10 } },
	{ 2, { 0xfb, 0x01 } },
	{ 2, { 0x35, 0x00 } },
	{ 7, { 0x3b, 0x03, 0x64, 0x1e, 0x04, 0x04, 0x00 } },
	{ 3, { 0x51, 0x01, 0xff } },
	{ 2, { 0x53, 0x2c } },
	{ 2, { 0x55, 0x00 } },
	{ 2, { 0x90, 0x03 } },
	{ 17, { 0x91, 0x89, 0x08, 0x00, 0x14, 0xd2, 0x00, 0x02, 0xb2, 0x02, 0x2b, 0x00, 0x0b, 0x05, 0x7a, 0x03, 0x68 } },
	{ 3, { 0x92, 0x10, 0xe0 } },
	{ 2, { 0xb2, 0x00 } },
	{ 2, { 0xb3, 0x12 } },
	{ 2, { 0xbb, 0x13 } },
};

/*
 * The PPS -- DSC's picture parameter set -- as the mainline port's panel driver packs it (panel-alldocube-u880.c:
 * u880_prepare: drm_dsc_pps_payload_pack of the config msm's dsi_populate_dsc_params completes: a picture 1600 x 2560,
 * slices 800 x 20, 8 bits a component and a pixel, block prediction, a line buffer of 9 bits): made once for this file
 * with the kernel tree's own functions (devices/u880/tools/dsc-pps), and the boot loader's own agrees in the 28 bytes it
 * showed of itself (logs of 2026-12-04). Not taken from the boot loader's buffer, which holds the packet it sent last: on
 * 2026-12-05 the rate control's table in it was zeros -- bytes 88 on. (Not what garbled the picture: with that same
 * buffer the picture was whole while the panel was left as the boot loader initialised it, runs 12 to 14.)
 */
static const uint8_t panel_pps[128] = {
	0x11, 0x00, 0x00, 0x89, 0x30, 0x80, 0x0a, 0x00, 0x06, 0x40, 0x00, 0x14, 0x03, 0x20, 0x03, 0x20,
	0x02, 0x00, 0x02, 0x91, 0x00, 0x20, 0x02, 0x47, 0x00, 0x0b, 0x00, 0x0c, 0x05, 0x0e, 0x03, 0x68,
	0x18, 0x00, 0x10, 0xe0, 0x03, 0x0c, 0x20, 0x00, 0x06, 0x0b, 0x0b, 0x33, 0x0e, 0x1c, 0x2a, 0x38,
	0x46, 0x54, 0x62, 0x69, 0x70, 0x77, 0x79, 0x7b, 0x7d, 0x7e, 0x01, 0x02, 0x01, 0x00, 0x09, 0x40,
	0x09, 0xbe, 0x19, 0xfc, 0x19, 0xfa, 0x19, 0xf8, 0x1a, 0x38, 0x1a, 0x78, 0x1a, 0xb6, 0x2a, 0xf6,
	0x2b, 0x34, 0x2b, 0x74, 0x3b, 0x74, 0x6b, 0xf4, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/*
 * The panel off and on with its init (the port's sequence by default: the boot loader's), the display controller's
 * interfaces stopped around it and on after it, as the mainline port brings a panel up -- on the links as the boot loader
 * left them, nothing reset. The panel is left on. The
 * chip is asked as the panel's follower at the end (the port's first contact).
 */
static void
panel_reinitialised(void)
{
	static const uint8_t sleep_out[1] = { 0x11 }, display_on[1] = { 0x29 };
	uint32_t found_ctrl[2], video_ctrl[2], vddio_at = 0, line = 0;
	uint64_t began = now_us();
	unsigned waited, notices;
	bool vddio;

	if (DSI_LINK(0) == 0 || DPU_INTF1 == 0) {
		say("nvt: the panel is left as it is: the SoC file does not say where its links are (display { dsi0, intf1 })\n");
		return;
	}
	dsi_links_map();
	display_clocks_said();
	say("nvt: the panel's links: dsi0 at %08x, dsi1 at %08x (its PHY 4 KB past each), the display controller's interfaces at "
	    "%08x and %08x\n", DSI_LINK(0), DSI_LINK(1), DPU_INTF1, DPU_INTF1 + 0x1000u);
	dsi_ctrl_said("after the links were mapped");
	intf_taken();
	for (unsigned i = 0; i < 2; i++) {
		if (dsi_at[i] == 0 || intf_at[i] == 0) {
			say("nvt: the panel is left as it is: dsi%u or intf%u could not be mapped\n", i, i + 1);
			return;
		}
	}
	if (!dsi_buffer_taken()) {
		say("nvt: the panel is left as it is\n");
		return;
	}
	dsi_ctrl_said("after the engine's buffer was taken");
	say("nvt: the two links' registers read now\n");
	for (unsigned i = 0; i < 2; i++) {
		found_ctrl[i] = rd(dsi_at[i] + DSI_CTRL);
		dsi_said(i, "as found (the picture is the boot loader's)");
	}
	for (unsigned i = 0; i < 2; i++) {
		for (unsigned k = 0; k < VIDEO_WORDS; k++) {
			video_found[i][k] = rd(dsi_at[i] + video_offsets[k]);
		}
		video_said(i, "as found (the picture is the boot loader's)");
	}
	intf_said("as found");
	phys_said("as found (the picture is the boot loader's)");
	dispcc_clocks_said("as found");
	say("nvt: the panel re-initialised, the mainline port's way: the display controller's interfaces stopped (the controllers "
	    "left as the boot loader has them, their video engines idle), the panel off and on in the stock order, its init -- the "
	    "boot loader's own sequence -- in %s to each link, the PPS, then the interfaces' timing on again%s\n",
	    dsi_low_power ? "low power" : "high speed",
	    dsi_reset_links ? ", the controllers soft-reset after the stop (nvt_dsi_reset=1)" : "");

	say("nvt: the PPS as the mainline port's panel driver packs it: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x "
	    "%02x %02x %02x ... %02x %02x %02x\n", panel_pps[0], panel_pps[1], panel_pps[2], panel_pps[3], panel_pps[4], panel_pps[5],
	    panel_pps[6], panel_pps[7], panel_pps[8], panel_pps[9], panel_pps[10], panel_pps[11], panel_pps[12], panel_pps[13],
	    panel_pps[14], panel_pps[15], panel_pps[85], panel_pps[86], panel_pps[87]);

	bus_record();
	gpio_output(PIN_RESET, false, PULL_NONE, 8);         /* the chip held in reset through it, as the bring-up has it */

	/* the panel's 0x0a as the boot loader left it, a check of the command path before anything is touched; and what else
	 * it says of itself, to be read again after this kernel's init */
	if (dsi_reads) {
		panel_status_read("before anything is touched");
		panel_registers_said("as the boot loader left it");
	}

	/*
	 * Off: the display controller's interfaces stopped, each its own (dpu_encoder_phys_vid_disable), the controllers left
	 * as the boot loader has them -- their video engines go idle of themselves once no pixel comes (run 12 of
	 * 2026-12-05), so the command engine is not blocked and nothing is reset. The port's way from here is a soft reset
	 * of the controllers, "since we have disabled INTF, the video engine won't stop so that the cmd engine will be
	 * blocked" (dsi_host.c, msm_dsi_host_disable) -- but the port then configures controllers and PHYs anew: on the boot
	 * loader's live PHY a controller so reset never takes its lanes out of stop again, low-power commands still going
	 * (runs 8 to 11 and 15), and without the reset the video comes back (runs 12 to 14).
	 */
	wr(intf_at[1] + INTF_TIMING_ENGINE_EN, 0);
	wr(intf_at[0] + INTF_TIMING_ENGINE_EN, 0);
	for (waited = 0; waited < 100000; waited += 100) {
		if (!(rd(intf_at[0] + INTF_TIMING_ENGINE_EN) & 1) && !(rd(intf_at[1] + INTF_TIMING_ENGINE_EN) & 1) &&
		    !(rd(dsi_at[0] + DSI_STATUS0) & DSI_VIDEO_ENGINE_BUSY) && !(rd(dsi_at[1] + DSI_STATUS0) & DSI_VIDEO_ENGINE_BUSY)) {
			break;
		}
		spin_us(100);
	}
	if (dsi_reset_links) {
		for (unsigned i = 0; i < 2; i++) {
			wr(dsi_at[i] + DSI_CLK_CTRL, rd(dsi_at[i] + DSI_CLK_CTRL) | DSI_CLOCKS_ON);
			wr(dsi_at[i] + DSI_RESET, 1);
			hakios_barrier();
			wait_ms(20);                              /* dsi_sw_reset's DSI_RESET_TOGGLE_DELAY_MS */
			wr(dsi_at[i] + DSI_RESET, 0);
			hakios_barrier();
		}
	}
	if (dsi_lanes_asked) {
		/* the stock's way out of a FIFO overflow (dsi_display_handle_fifo_overflow): the lanes asked for until ready, let go */
		for (unsigned i = 0; i < 2; i++) {
			vm_offset_t phy = ml_io_map(DSI_PHY(i), 0x200);

			if (phy == 0) {
				continue;
			}
			for (waited = 0; waited < 10; waited++) {
				wr(phy + PHY_LANE_REQUEST, PHY_LANES);
				hakios_barrier();
				spin_us(200);
				if (rd(phy + PHY_LANE_READY) == PHY_LANES) {
					break;
				}
			}
			wr(phy + PHY_LANE_REQUEST, 0);
			hakios_barrier();
			say("nvt: phy%u: the lanes asked for: ready %08x after %u tries\n", i, rd(phy + PHY_LANE_READY), waited);
		}
	}
	say("nvt: the interfaces stopped, the controllers' video engines idle after %u us\n", waited);
	intf_said("stopped");
	dsi_said(0, "the interfaces stopped, the controller as found");
	dsi_said(1, "the interfaces stopped, the controller as found");
	phys_said("the interfaces stopped");
	dispcc_clocks_said("the interfaces stopped");
	for (unsigned i = 0; i < 2; i++) {
		video_put_back(i, "after");
		video_said(i, "the interfaces stopped, the controller as found");
	}

	/* the panel off, the stock order */
	say("nvt: the panel off for %u ms: its reset, enn, 5 ms, enp, vddio\n", panel_off_ms);
	gpio_output(PIN_PANEL_RESET, false, PULL_NONE, 8);
	gpio_output(PIN_PANEL_ENN, false, PULL_NONE, 8);
	wait_ms(5);
	gpio_output(PIN_PANEL_ENP, false, PULL_NONE, 8);
	gpio_configure(PIN_SDA, 0, PULL_NONE, 2, false);
	gpio_configure(PIN_SCL, 0, PULL_NONE, 2, false);
	gpio_configure(PIN_INT, 0, PULL_NONE, 2, false);
	vddio = supply_on(PANEL_VDDIO, 1800, &vddio_at);
	if (vddio) {
		supply_off(PANEL_VDDIO, &vddio_at);
	}
	wait_ms(panel_off_ms);
	panel_lines_said("with the panel off, just before it comes on");

	/* on, the stock order (qcom,mdss-dsi-reset-sequence: high 10 ms, low 10 ms, high 10 ms) */
	if (vddio) {
		(void)supply_on(PANEL_VDDIO, 1800, &vddio_at);
	}
	wait_ms(20);
	gpio_output(PIN_PANEL_ENP, true, PULL_NONE, 8);
	wait_ms(5);
	gpio_output(PIN_PANEL_ENN, true, PULL_NONE, 8);
	wait_ms(10);
	gpio_output(PIN_PANEL_RESET, true, PULL_NONE, 8);
	wait_ms(10);
	gpio_output(PIN_PANEL_RESET, false, PULL_NONE, 8);
	wait_ms(10);
	gpio_output(PIN_PANEL_RESET, true, PULL_NONE, 8);
	wait_ms(10);
	panel_lines_said("the panel on (vddio, 20 ms, enp, 5 ms, enn, 10 ms, its reset high 10, low 10, high 10 ms), 10 ms on");

	/*
	 * The init, to link 0 then link 1, each packet alone on its link (the port's: no broadcast, no sync). The controllers
	 * are as the boot loader left them, video mode still set and their video engines idle with no pixel coming -- the
	 * port's command path around each packet (dsi_xfer) takes them as it finds them.
	 */
	dsi_sent = dsi_lost = dsi_first_lost = dsi_longest_us = 0;
	dsi_traced = 0;
	/* the boot loader's way ("FD 03"): each packet on link 0, then on link 1; every command a DCS long write */
	for (unsigned i = 0; i < sizeof panel_init / sizeof panel_init[0]; i++) {
		for (unsigned link = 0; link < 2; link++) {
			(void)dsi_xfer(link, 0x39, panel_init[i].bytes, panel_init[i].len, false);
		}
	}
	for (unsigned link = 0; link < 2; link++) {
		(void)dsi_xfer(link, 0x05, sleep_out, 1, false);
	}
	wait_ms(100);                                 /* its "FF 64": 100 ms after 0x11 */
	for (unsigned link = 0; link < 2; link++) {
		(void)dsi_xfer(link, 0x05, display_on, 1, false);
	}
	notices = dsi_sent;
	wait_ms(20);                                      /* ... and 20 after 0x29 */
	for (unsigned link = 0; link < 2; link++) {
		(void)dsi_xfer(link, 0x0a, panel_pps, sizeof panel_pps, false);
	}
	say("nvt: the init, the boot loader's sequence: %u packets to each link before the PPS, %u packets lost of %u (the first "
	    "lost: %u), the longest wait %u us\n", notices / 2, dsi_lost, dsi_sent, dsi_first_lost, dsi_longest_us);
	{
		char text[8 * DSI_WAITED_MOST];
		unsigned n = 0;

		for (unsigned i = 0; i < dsi_sent && i < DSI_WAITED_MOST; i++) {
			n += (unsigned)snprintf(text + n, sizeof text - n, "%s%u", i ? " " : "", dsi_waits[i]);
		}
		say("nvt: each packet's wait, in microseconds, of the two bytes' and more (link 0, link 1, by pairs): %s\n", text);
	}
	dsi_said(0, "after the init, the video still off");
	dsi_said(1, "after the init, the video still off");
	if (dsi_reads) {
		panel_status_read("after the init, the video still off");
		panel_registers_said("after this kernel's init, the video still off");
	}

	for (unsigned i = 0; i < 2; i++) {
		video_ctrl[i] = dsi_video_ctrl != 0 ? dsi_video_ctrl : found_ctrl[i];
	}

	/*
	 * Video: the interfaces' timing engines on again, the slave's then the master's, back to back -- as the boot loader and
	 * Android start them (the port's, the master alone through CTL_INTF_MASTER, left the slave off here, and one started by
	 * hand 4 ms later stood 327 lines from the other: run 8); the master's line count waited into the active area (the
	 * stock's: vsw + vbp = 100 lines); then both links' video on.
	 */
	for (unsigned i = 0; i < 2; i++) {
		wr(dsi_at[i] + DSI_FIFO_STATUS, rd(dsi_at[i] + DSI_FIFO_STATUS));      /* what was latched is acknowledged: from here on is new */
		wr(dsi_at[i] + DSI_INTR_CTRL, rd(dsi_at[i] + DSI_INTR_CTRL));
	}
	wr(intf_at[1] + INTF_TIMING_ENGINE_EN, 1);
	wr(intf_at[0] + INTF_TIMING_ENGINE_EN, 1);
	for (waited = 0; waited < 100000; waited += 50) {
		line = rd(intf_at[0] + INTF_LINE_COUNT) & 0xffff;
		if (line > 120 && line < 2400) {
			break;
		}
		spin_us(50);
	}
	for (unsigned i = 0; i < 2; i++) {
		wr(dsi_at[i] + DSI_CTRL, video_ctrl[i]);
	}
	wait_ms(100);
	intf_said("the video on, 100 ms on");
	say("nvt: intf1's line %u when the video was switched on\n", line);
	dsi_said(0, "the video on, 100 ms on");
	dsi_said(1, "the video on, 100 ms on");
	phys_said("the video on, 100 ms on");
	video_said(0, "the video on, 100 ms on");
	video_said(1, "the video on, 100 ms on");
	dispcc_clocks_said("the video on, 100 ms on");
	say("nvt: the video on, 100 ms on: the lanes of dsi0 %s, of dsi1 %s\n", link_stuck(0) ? "IN STOP (the video does not go out)" :
	    "carrying the video", link_stuck(1) ? "IN STOP (the video does not go out)" : "carrying the video");
	if (dsi_reads) {
		panel_status_read("with the video on");
	}
	say("nvt: the panel re-initialised in %u ms and left on (its vddio, enp, enn and reset as the stock has them on); the links' "
	    "video as found\n", (unsigned)((now_us() - began) / 1000));
	(void)follower_asked();
}

/*
 * nvt_scan=28's last step, after the chip's bring-up (registers_probed(), from the thread): the controller's registers that
 * were not read here before, one at a time and each said before it is read -- for a day a diagnostic line wants them. An
 * address this generation does not decode answers a synchronous external abort, the kernel's panic, and with it the run
 * ends: the log says which address was read next. The most wanted first.
 */
/*
 * The two interfaces of the display controller, each said before it is read: mainline's INTF register map (dpu_hw_intf.c) up
 * to what the port's snapshot of the boot loader's state read without harm (0x300: with 0x400 it reset the SoC) -- for the
 * question how two bonded interfaces are kept in step (the boot loader's 12 lines apart; these restarts 300 to 700).
 */
static void
intfs_probed(void)
{
	static const uint32_t offsets[] = { 0x004, 0x008, 0x00c, 0x014, 0x01c, 0x024, 0x02c, 0x034, 0x03c, 0x040, 0x050, 0x060, 0x064,
		                            0x068, 0x084, 0x08c, 0x090, 0x0a8, 0x170, 0x1c4, 0x210, 0x25c, 0x26c };

	say("nvt: the display controller's interfaces read now, one register at a time (one the SoC does not take is the end of the "
	    "run)\n");
	for (unsigned i = 0; i < 2; i++) {
		for (unsigned k = 0; k < sizeof offsets / sizeof offsets[0]; k++) {
			uint32_t value;

			say("nvt: intf%u: 0x%03x read next\n", i + 1, offsets[k]);
			value = rd(intf_at[i] + offsets[k]);
			say("nvt: intf%u: 0x%03x = %08x\n", i + 1, offsets[k], value);
		}
	}
}

static void
registers_probed(void)
{
	static const uint32_t offsets[] = { 0x0c0, 0x0b4, 0x068, 0x0bc, 0x0c4, 0x0b0, 0x0b8, 0x2d8, 0x108 };
	vm_offset_t at = dsi_at[0];

	if (at == 0) {
		return;
	}
	say("nvt: dsi0's registers read one at a time now, each said before it is read (an undecoded one is the end of the run)\n");
	for (unsigned i = 0; i < sizeof offsets / sizeof offsets[0]; i++) {
		uint32_t value;

		say("nvt: dsi0: 0x%03x read next\n", offsets[i]);
		value = rd(at + offsets[i]);
		say("nvt: dsi0: 0x%03x = %08x\n", offsets[i], value);
	}
}
#endif /* HAKIOS_MMIO_TEST */

/* Steps 1 to 4 (this file's head): the chip ready to be read, not there (for a reason said), or the steps asked for made. */
enum bring_up { READY, NO_CHIP, STEPS_MADE };

static enum bring_up
bring_up(void)
{
	uint8_t address;
	bool in_boot_loader;

	show_pins();
	if (steps < 2) {
		return STEPS_MADE;
	}
	say("nvt: step 2: the interrupt's pin an input, the chip held in reset%s\n",
	    SUPPLIED ? ", its supplies asked for" : " (its supplies are not this driver's to switch)");
	pins_record();
#ifndef HAKIOS_MMIO_TEST
	if (scan_asked == 30) {
		/*
		 * nvt_scan=30 (the Alldocube U880, 2026-12-05): the chip asked under the panel as the boot loader left it, the
		 * experiment of the day that found the first bit of every transaction (woken_asked(); its reset pin is the pad's
		 * own, pulled down until it lets it go)
		 */
		woken_asked();
		return NO_CHIP;
	}
	if (scan_asked == 28 || scan_asked == 30) {
		asked_said("the chip as the kernel found it, before this driver drives anything, asked", 60);
	}
#endif
	gpio_output(PIN_RESET, false, PULL_NONE, 8);
	if (porz_ms != 0) {
		/*
		 * nvt_porz_ms (the Alldocube U880, 2026-12-04): the chip's four lines driven low for that long BEFORE its supplies
		 * are asked for, and kept low nvt_porz_hold_ms after. The firmware's chain leaves the bus's two lines as outputs
		 * driving high; with the chip's supplies off, that 1.8 V reaches its unpowered supply through the pins'
		 * protection diodes, and whatever domain of the chip it keeps alive does not go through a power-on reset when
		 * the supplies come: the chip has answered nothing here in every run made with the lines high at that moment,
		 * and runs on with what it had (a run with the supplies on for ten milliseconds has left it in a state Android's
		 * own driver could not recover from). With the lines low nothing reaches it: the domain discharges through its
		 * own leakage, in its own time.
		 */
		gpio_output(PIN_SDA, false, PULL_NONE, 16);
		gpio_output(PIN_SCL, false, PULL_NONE, 16);
		gpio_output(PIN_INT, false, PULL_NONE, 2);
		say("nvt: the chip's four lines driven low %u ms before its supplies are asked for (nvt_porz_ms=%u), and %u ms after\n",
		    porz_ms, porz_ms, porz_hold_ms);
		wait_ms(porz_ms);
	}
	int_rest();
	say("nvt: the interrupt's line %s as the chip is held in reset (nvt_int=%u)\n", int_at_power == 0 ? "an input pulled down" :
	    int_at_power == 2 ? "driven low" : int_at_power == 3 ? "driven high" : "an input pulled up", int_at_power);
	wait_ms(1);
#ifndef HAKIOS_MMIO_TEST
	if (scan_asked == 29) {
		video_restarted();                /* (the panel as the boot loader left it: the chip's bring-up goes on after it) */
	}
	if (scan_asked == 28) {
		/*
		 * nvt_scan=28 (the Alldocube U880, 2026-12-05): the panel re-initialised first, the mainline port's way
		 * (panel_reinitialised()), and the chip's bring-up as ever after it -- the chip is the panel's other half, and never
		 * answered under a panel this kernel had left dark (nvt_steps=2 stops right after the panel). Until this the panel
		 * was re-initialised in nvt_scan=18 to 27 with the engine reading its packets from the wrong memory; and the video
		 * restart of the first runs of this (8 to 11) soft-reset the controllers, which leaves the lanes in stop.
		 */
		panel_reinitialised();
		woken_asked();                     /* (the chip with its firmware up, the clock waited for: the stock's and the port's frames) */
		return NO_CHIP;
	}
	if (scan_asked == 17) {
		/* the links' command engines and the boot loader's buffer read; then the chip as the panel's follower */
		dsi_peeked();
		return NO_CHIP;
	}
	if (scan_asked == 16) {
		/*
		 * nvt_scan=16 (the Alldocube U880, 2026-12-04): the mainline port's first contact and nothing more -- the chip's reset
		 * released, 50 ms, the reset state read on its own event page; no rail voted, nothing else asked or driven. The first
		 * thing to run once the chip answers in Android again.
		 */
		(void)follower_asked();
		return NO_CHIP;
	}
	if (scan_asked == 15) {
		/* whether the panel's reset pin can be driven at all; then the chip as the panel's follower */
		reset_pin_probed();
		return NO_CHIP;
	}
	if (scan_asked == 14) {
		/* the panel's links and its reset: the video off, the reset made, the chip asked; then the whole panel cycled */
		panel_probed();
		return NO_CHIP;
	}
	if (scan_asked == 13) {
		/* the two DSI links read; the panel's reset line alone, then the chip as the panel's follower */
		links_said();
		reset_line_asked();
		return NO_CHIP;
	}
	if (scan_asked == 11 || scan_asked == 12) {
		/* the mainline port's: the panel's power cycled under the chip, then the chip asked as the panel's follower */
		chip_supplies_cycled = scan_asked == 12;
		another_bus_asked();
		panel_cycled();
		return NO_CHIP;
	}
	if (scan_asked == 7) {
		/* the chip asked with whatever its rails are as the kernel found them (nothing is asked of RPMh) */
		if (pmic_snoop != 0) {
			pmic_snoop_say();
		}
		explore();
		return NO_CHIP;
	}
	if (scan_asked == 10) {
		lines_drained();
		return NO_CHIP;
	}
	if (scan_asked >= 8) {
		/* the rails' registers and the pads as the kernel found them, before this driver's votes */
		rails_said("as the kernel found them");
		pads_said("as the kernel found them");
		gpio_configure(PIN_INT, 0, PULL_UP, 2, false);
		gpio_output(PIN_RESET, false, PULL_NONE, 8);
	}
#endif
	if (WIRED->io_supply != NULL && !supply_on(WIRED->io_supply, IO_MILLIVOLTS, &io_supply_at)) {
		return NO_CHIP;
	}
	if (WIRED->analog_supply != NULL && !supply_on(WIRED->analog_supply, analog_mv, &analog_supply_at)) {
		return NO_CHIP;
	}
	if (SUPPLIED && settle_ms != SUPPLY_SETTLE_MS) {
		say("nvt: %u ms from the supplies asked for to the reset let go (nvt_settle_ms=%u)\n", settle_ms, settle_ms);
	}
	if (SUPPLIED && porz_ms == 0) {
		wait_ms(settle_ms);
	}
#ifndef HAKIOS_MMIO_TEST
	if (scan_asked >= 8) {
		rails_said("with this driver's votes");
		pads_said("with this driver's votes");
		gpio_configure(PIN_INT, 0, PULL_UP, 2, false);
		gpio_output(PIN_RESET, false, PULL_NONE, 8);
		wait_ms(100);
	}
	if (pmic_snoop != 0) {
		pmic_snoop_say();
	}
	if (scan_asked >= 2) {
		explore();
		return NO_CHIP;
	}
#endif
	if (porz_ms != 0) {
		/* the supplies on, the chip still in reset with the bus's lines low: then the bus let go (its pull-ups take it high), and the reset */
		unsigned level;

		wait_ms(porz_hold_ms);
		gpio_configure(PIN_SDA, 0, PULL_UP, 2, false);
		gpio_configure(PIN_SCL, 0, PULL_UP, 2, false);
		spin_us(100);
		level = gpio_get(PIN_SDA) | gpio_get(PIN_SCL) << 1;
		int_rest();
		gpio_output(PIN_RESET, true, PULL_NONE, 8);
		say("nvt: the bus let go %u ms after the supplies, its lines reading %u %u; the reset let go then\n", porz_hold_ms,
		    level & 1, level >> 1);
		line_said("right after the reset");
		address = address_wait("the reset let go %u ms after a power-on with its lines low", first_wait_ms);
		if (address == 0) {
			return NO_CHIP;
		}
		goto found;
	}
	if (steps < 3) {
		return STEPS_MADE;
	}
	say("nvt: step 3: the reset let go after %u ms, the chip asked until it answers\n", RESET_LOW_MS);
	rise_said();
	reset_pulse();
	line_said("right after the reset");
	/* (the chip answers its firmware address from its reset on, in its boot loader too: found here, before anything is read) */
	address = address_wait("the pin's reset", first_wait_ms);
	if (address == 0) {
		line_said("after nobody answered");
#ifndef HAKIOS_MMIO_TEST
		if (scan_asked != 0) {
			scan_said();
		}
#endif
		/* its boot loader, the two ways in that there are, the line driven until the chip answers or the asking ends */
		reset_with_line(false);
		address = address_wait("a reset with its interrupt's line driven low", ADDRESS_WAIT_MS);
		line_freed();
	}
	if (address == 0) {
		reset_with_line(true);
		address = address_wait("a reset with its interrupt's line driven high", ADDRESS_WAIT_MS);
		line_freed();
	}
	if (address == 0 && reset_command()) {
		address = address_wait("the reset command", ADDRESS_WAIT_MS);
	}
	if (address == 0) {
		/* the lines may rise too slowly for 100 kHz: the same at a quarter of it (25 kHz) */
		i2c_gpio_half_us = 20;
		say("nvt: nobody answers at 100 kHz: the bus at 25 kHz\n");
		rise_said();
		reset_pulse();
		address = address_wait("the pin's reset, at 25 kHz", ADDRESS_WAIT_MS);
	}
	if (address == 0) {
		reset_with_line(false);
		address = address_wait("a reset with its interrupt's line driven low, at 25 kHz", ADDRESS_WAIT_MS);
		line_freed();
	}
	if (address == 0) {
		reset_with_line(true);
		address = address_wait("a reset with its interrupt's line driven high, at 25 kHz", ADDRESS_WAIT_MS);
		line_freed();
	}
	if (address == 0) {
		return NO_CHIP;
	}
found:
	data_address = address;
	in_boot_loader = address != NVT_FIRMWARE_ADDRESS && firmware != NULL && firmware_asked != 0;
	if (in_boot_loader) {
		/*
		 * The chip in its boot loader at the reset's release (the Alldocube U880's comes up there when its interrupt's
		 * line is low as its supplies come on -- as Android's kernel has the line: nvt_int=0): the firmware's section
		 * brings it from there, and no reset state is to be read until it runs its firmware.
		 */
		say("nvt: the chip is in its boot loader at the reset's release: brought from there (nvt_fw=%u)\n", firmware_asked);
	} else if (!reset_state_wait("the pin's reset", RESET_READY_TRIES) && !(reset_command() && reset_state_wait("the reset command", RESET_STATE_TRIES))) {
		return NO_CHIP;
	}
	if (steps < 4) {
		return STEPS_MADE;
	}
	if (!in_boot_loader) {
		say("nvt: step 4: the chip's firmware's information (the bus's pins gpio%u, gpio%u)\n", PIN_SDA, PIN_SCL);
		if (!identify()) {
			return NO_CHIP;
		}
	}
	if (firmware != NULL) {
		/* nvt_fw (the firmware's section): the chip's flash against the file, the file written when it is to be */
		enum firmware_outcome outcome = firmware_brought();

		if (outcome != FIRMWARE_KEPT || in_boot_loader) {
			say("nvt: step 4 again, after the firmware\n");
			if (!identify()) {
				return NO_CHIP;
			}
		}
		if (outcome == FIRMWARE_FAILED) {
			return NO_CHIP;
		}
	}
	return steps < 5 ? STEPS_MADE : READY;
}

/*
 * touchscreen=-1: step 1 and the reads of step 4 alone, nothing written: the chip asked as the firmware left it, once
 * (nothing was reset that it could be waited for), from the event buffer and for its reset state as it is; nothing but
 * the bus's two pins is touched, those given back as found.
 */
static void
look(void)
{
	uint8_t state = 0;
	uint32_t reset_cfg = rd(GPIO_CFG(PIN_RESET)), reset_io = rd(GPIO_IO(PIN_RESET));

	say("nvt: touchscreen=-1: looking only\n");
	show_pins();
#ifndef HAKIOS_MMIO_TEST
	rails_said("as the kernel found them");
#endif
	if ((reset_cfg & CFG_OUTPUT) && !(reset_io & 2)) {
		say("nvt: the chip is held in reset as found (gpio%u drives low): it is not expected to answer\n", PIN_RESET);
	}
	say("nvt: step 4, as it was left (steps 2 and 3 are not made): the event buffer, the reset state\n");
	data_address = address_found("as it was left");
	if (data_address != 0 && regs_read(NVT_REG_RESET_STATE, &state, 1)) {
		say("nvt: the reset state 0x%02x%s\n", state, nvt_reset_state_said(state) ? "" : ": not one this driver has a name for");
	}
	say("nvt: touchscreen=-1: nothing powered, configured or written\n");
}

/*
 * The bus's clock for the reports, as the board's mainline card has it (nvt_i2c_khz=N; 0: the hand's slow way, 100 kHz). For the
 * Alldocube U880 mainline's card runs that bus at 400 kHz -- "the 100 kHz default could not keep up with ~350 IRQs/s x 60 bytes
 * (clumped drags, lost taps)" -- and the slow way's 7 ms for a report was longer than the chip keeps one: runs 95 to 97 of
 * 2026-12-06 read every move of a swipe and not one record saying a finger up. The fast way is taken only if the data line rises
 * within some 300 ns and the chip's information reads the same at it as at 100 kHz; else the slow way stays, and that is said.
 */
static void
bus_fast(void)
{
	uint8_t slow[NVT_FW_INFO_BYTES + 1], fast[NVT_FW_INFO_BYTES + 1];
	uint32_t bit_ns;
	unsigned reads, ns_a_read, at;
	uint64_t start;
	bool same;

	if (bus_khz == 0 || __atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		return;
	}
	if (bus_khz > 400) {
		bus_khz = 400;                   /* (mainline's card's, and I2C's fast mode: no faster) */
	}
	if (!bus_take()) {
		say("nvt: the bus's clock stays at 100 kHz: %s\n", failed);
		return;
	}
	reads = i2c_gpio_rise_reads(&i2c_bus, 16, &ns_a_read);
	bus_give_back();
	say("nvt: the data line, let go, reads high at its %s read (a read of the pin takes %u ns): it rises within some %u ns\n",
	    reads == 0 ? "first" : reads == 1 ? "second" : "third or a later", ns_a_read, (reads + 2) * ns_a_read);
	if (reads > 1) {
		say("nvt: too slowly for the fast way (I2C's fast mode: 300 ns): the bus stays at 100 kHz\n");
		return;
	}
	if (!regs_read(NVT_REG_FW_INFO, slow, sizeof(slow))) {
		say("nvt: the chip's information not read at 100 kHz (%s): the bus stays there\n", failed);
		return;
	}
	bit_ns = 1000000u / bus_khz;
	i2c_gpio_low_ns = bit_ns - 1200u > 1300u ? bit_ns - 1200u : 1300u;
	i2c_gpio_high_ns = bit_ns - i2c_gpio_low_ns - 450u;
	i2c_gpio_fast = true;
	start = now_us();
	same = regs_read(NVT_REG_FW_INFO, fast, sizeof(fast));
	i2c_gpio_fast = false;
	for (at = 0; same && at < sizeof(slow); at++) {
		if (slow[at] != fast[at]) {
			break;
		}
	}
	if (!same || at < sizeof(slow)) {
		say("nvt: the bus at %u kHz: the chip's information reads %s than at 100 kHz: the bus stays at 100 kHz\n", bus_khz,
		    same ? "other words" : "not at all");
		return;
	}
	i2c_gpio_fast = true;
	say("nvt: THE BUS RUNS AT %u kHz FROM HERE ON (nvt_i2c_khz=%u; mainline's card for this tablet runs it at 400): the chip's "
	    "information read the same, %u bytes in %u us\n", bus_khz, bus_khz, (unsigned)sizeof(fast), (unsigned)(now_us() - start));
}

/* ---- the thread ------------------------------------------------------------------------------------------- */

static bool looking_only;              /* touchscreen=-1 */

/* The chip is the thread's from here until it calls done(); false once the run's end has it. */
static bool
begin(void)
{
	__atomic_store_n(&busy, true, __ATOMIC_SEQ_CST);
	if (__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
		return false;
	}
	return true;
}

static void
done(void)
{
	__atomic_store_n(&busy, false, __ATOMIC_SEQ_CST);
}

/* looks in a row the chip has not answered, resets made for that, and when the chip last answered and last did not */
static struct { unsigned failures, resets; uint64_t last_good_us, last_failure_us; } trouble;

static void
heard(uint64_t now)
{
	if (trouble.failures >= TROUBLE_LOOKS / 4) {
		say("nvt: the chip answers again %llu ms after it last did\n", (now - trouble.last_good_us) / 1000);
	}
	trouble.failures = 0;
	trouble.last_good_us = now;
	if (trouble.resets != 0 && now - trouble.last_failure_us >= TROUBLE_FORGOTTEN_US) {
		trouble.resets = 0;
	}
}

/* A report's bytes as the chip gave them (nvt_trace=1): the first few with a finger in them */
static void
say_frame(const uint8_t *data, bool whole)
{
	char text[3 * NVT_FRAME_BYTES + 1];

	for (unsigned i = 0; i < NVT_FRAME_BYTES; i++) {
		snprintf(text + 3 * i, 4, "%02x ", data[i]);
	}
	text[3 * NVT_FRAME_BYTES - 1] = '\0';
	say("nvt:   the report as read, %u bytes from 0x00, the line %s (%s checksum): %s\n", NVT_FRAME_BYTES,
	    gpio_get(PIN_INT) ? "high" : "low", whole ? "its" : "NO", text);
}

/*
 * What the last looks brought, each kept as it was made -- when it began after the look before it, how long the chip's line was
 * waited for before it, what it read and how long that took, the line after it -- for the run's log: the last TRACE_LOOKS of any
 * kind, and the last TRACE_FINGER_LOOKS with a finger in them. Said at most TRACE_MOST times a run, when a gesture ends (a record
 * says the last finger up; nvt_lift_ms says the fingers up; the chip can no longer be asked) and once when nothing with a finger in
 * it comes for TRACE_SILENT_US with a finger down. For the Alldocube U880, whose swipes' last records a look every 14 ms never read
 * (runs 95 and 96 of 2026-12-06): what the chip gives at a gesture's end is to be seen before anything more is made of it.
 */
#define LOOK_NOTHING            0       /* all ones: nothing pending, as the chip's buffer reads then */
#define LOOK_NOT_ONE            1       /* bytes whose checksum does not hold: not a report */
#define LOOK_NO_FINGER          2       /* a report without a finger in it */
#define LOOK_FINGERS            3       /* a report with a finger in it */
#define LOOK_FAILED             4       /* the chip did not answer the read */

struct nvt_look {
	uint64_t after_us;                    /* when it began, after the look before it began */
	uint32_t waited_us;                   /* the line waited for before it, when a wait was made */
	uint32_t read_us;                     /* the read's time */
	uint8_t kind;
	bool line;                            /* the line before the read */
	bool waited, risen, latched;          /* the line was waited for before it; its rise came; the latch alone saw it */
	bool whole, after;                    /* the checksum held; the line after the read */
	uint8_t event[NVT_CONTACTS];
	uint16_t x[NVT_CONTACTS], y[NVT_CONTACTS];
	uint8_t bytes[NVT_FRAME_BYTES];       /* what was read, whole, for what is not a report */
};

static struct nvt_look looks[TRACE_LOOKS], finger_looks[TRACE_FINGER_LOOKS];
static uint32_t looks_kept, finger_looks_kept;
static struct nvt_look kept_look;        /* the one being made */
static uint64_t look_started_us;
static bool answered;                    /* the read before succeeded: the line is waited for after it, then */
static struct { bool made, risen, latched; uint32_t us; } waited;   /* the wait for the line before the look being made, when one
	                                                             * was made; latched: its rise was seen by the latch alone */

static void
look_begin(bool line)
{
	uint64_t now = now_us();

	kept_look.after_us = look_started_us == 0 ? 0 : now - look_started_us;
	kept_look.read_us = 0;
	kept_look.kind = LOOK_FAILED;
	kept_look.line = line;
	kept_look.whole = false;
	kept_look.after = false;
	kept_look.waited = waited.made;
	kept_look.risen = waited.risen;
	kept_look.latched = waited.latched;
	kept_look.waited_us = waited.us;
	memset(kept_look.bytes, 0, sizeof(kept_look.bytes));
	look_started_us = now;
}

static void
look_kept(uint8_t kind, const uint8_t *data, const struct nvt_frame *frame, bool whole)
{
	kept_look.kind = kind;
	kept_look.read_us = (uint32_t)(now_us() - look_started_us);
	kept_look.after = gpio_get(PIN_INT);
	kept_look.whole = whole;
	memcpy(kept_look.bytes, data, sizeof(kept_look.bytes));
	if (frame != NULL) {
		for (unsigned i = 0; i < NVT_CONTACTS; i++) {
			kept_look.event[i] = frame->event[i];
			kept_look.x[i] = frame->x[i];
			kept_look.y[i] = frame->y[i];
		}
	}
	looks[looks_kept++ % TRACE_LOOKS] = kept_look;
	if (kind == LOOK_FINGERS) {
		finger_looks[finger_looks_kept++ % TRACE_FINGER_LOOKS] = kept_look;
	}
}

/* one kept look, as a line: what it read, and the chip's line around it */
static void
say_look(const struct nvt_look *n)
{
	char wait[48], what[NVT_CONTACTS * 40 + 64], line[NVT_CONTACTS * 40 + 240];
	size_t at = 0;
	int put;

	if (n->waited) {
		snprintf(wait, sizeof wait, n->latched ? ", its edge latched %u us on" : n->risen ? ", its rise waited for %u us" :
		    ", %u us waited in vain for its rise", n->waited_us);
	} else {
		wait[0] = '\0';
	}
	switch (n->kind) {
	case LOOK_FAILED:
		snprintf(what, sizeof what, "the chip did not answer");
		break;
	case LOOK_NOTHING:
		snprintf(what, sizeof what, "nothing pending (all ones)");
		break;
	case LOOK_NOT_ONE:
		(void)snprintf(what, sizeof what, "not a report (no checksum)");
		break;
	case LOOK_NO_FINGER:
		snprintf(what, sizeof what, "a report without a finger in it");
		break;
	default:
		for (unsigned i = 0; i < NVT_CONTACTS && n->event[i] != 0 && at < sizeof(what); i++) {
			put = snprintf(what + at, sizeof(what) - at, "%sfinger %u %s at %u, %u", at != 0 ? "; " : "", i,
			    n->event[i] == NVT_EVENT_UP ? "up" : n->event[i] == NVT_EVENT_DOWN ? "down" : "moves", n->x[i], n->y[i]);
			if (put < 0 || (size_t)put >= sizeof(what) - at) {
				break;
			}
			at += (size_t)put;
		}
		break;
	}
	snprintf(line, sizeof line, "nvt:   look %llu us after the one before it, the line %s%s, read in %u us: %s; the line %s after it",
	    (unsigned long long)n->after_us, n->line ? "high" : "low", wait, n->read_us, what, n->after ? "high" : "low");
	say("%s\n", line);
	if (n->kind == LOOK_NOT_ONE || n->kind == LOOK_NO_FINGER) {
		/* what is not a report, or a report without a finger: the frame as it was read, whole (what the chip gives at a
		 * gesture's end is to be seen before anything more is made of it) */
		char bytes[3 * NVT_FRAME_BYTES + 40];

		at = (size_t)snprintf(bytes, sizeof bytes, "nvt:     as read:");
		for (unsigned i = 0; i < NVT_FRAME_BYTES && at < sizeof(bytes); i++) {
			put = snprintf(bytes + at, sizeof(bytes) - at, " %02x", n->bytes[i]);
			if (put < 0 || (size_t)put >= sizeof(bytes) - at) {
				break;
			}
			at += (size_t)put;
		}
		say("%s\n", bytes);
	}
}

static void
say_trace(void)
{
	static const char *const why[] = { NULL, "a record said the last finger up", "nothing with a finger in it came while a finger was down",
		                           "nvt_lift_ms said the fingers up", "the chip could no longer be asked" };
	uint8_t reason = trace_due;
	uint32_t kept = finger_looks_kept, all_kept = looks_kept;
	uint32_t fingers = kept < TRACE_FINGER_LOOKS ? kept : TRACE_FINGER_LOOKS;
	uint32_t all = all_kept < TRACE_LOOKS ? all_kept : TRACE_LOOKS;

	trace_due = 0;
	gesture = false;
	finger_looks_kept = 0;                 /* (the next gesture's are not mixed with these) */
	if (reason == 0 || reason >= sizeof(why) / sizeof(why[0])) {
		return;
	}
	if (seen.traces == TRACE_MOST) {
		seen.traces++;
		say("nvt: the trace: no more of it said in this run\n");
		return;
	}
	if (seen.traces > TRACE_MOST) {
		return;
	}
	seen.traces++;
	say("nvt: trace %u of %u (%s): the last %u looks with a finger in them, the oldest first, then the last %u looks of any kind, the "
	    "newest last\n", seen.traces, TRACE_MOST, why[reason], fingers, all);
	for (uint32_t i = 0; i < fingers; i++) {
		say_look(&finger_looks[(kept - fingers + i) % TRACE_FINGER_LOOKS]);
	}
	say("nvt:   --\n");
	for (uint32_t i = 0; i < all; i++) {
		say_look(&looks[(all_kept - all + i) % TRACE_LOOKS]);
	}
}

static bool test_window;                /* nvt_irq_test=1: the look is in the window where the thread waits as with a finger down */

/*
 * One look at the chip: its report read whole, as the mainline port's driver reads it at every interrupt (NVT_TS_NT365XX_BUF_SIZE
 * bytes from 0x00: the records, the pressure's high bytes, the checksum), and told of as it tells of one. False: the chip is given up.
 *
 * That driver reads when the chip's line rises, and at no other time, and never resets the chip while it runs. Here, with nobody
 * down, the line is looked at every POLL_MS, and the chip is read on every look while the line is high and on every IDLE_LOOKS-th
 * look otherwise, so that a report whose rise was missed is read all the same. With a finger down the chip is read at the rise of
 * its line (line_wait(): as there, where a look every 14 ms missed the last record of every swipe, the one that says the finger
 * up -- runs 95 and 96 of 2026-12-06), and after LINE_WAIT_US without a rise all the same. What a read brings when the chip has
 * nothing to say is not a report: on the Alldocube U880 all ones after the first touch, and before it the frame the chip's start
 * left without its checksum (run 60 of 2026-12-05) -- nothing is due, and nothing is made of it: a finger stays down until its
 * record lifts it, as there, unless nvt_lift_ms says otherwise. What is this driver's own is for a chip that stops answering on the
 * bus: its fingers are lifted after LIFT_US of that, and after TROUBLE_LOOKS looks of it the pin's reset, as many times as
 * TROUBLE_RESETS.
 */
static bool
poll_once(unsigned tick)
{
	static uint8_t data[NVT_FRAME_BYTES];
	struct nvt_frame frame;
	bool down = down_mask != 0, got, whole = false, fingers = false, pending, latched, again = true, ones = true;
	uint8_t kind = LOOK_FAILED;
	uint64_t now;

	now = now_us();
	if (down && lift_ms != 0 && now - last_finger_us >= (uint64_t)lift_ms * 1000) {
		/* nvt_lift_ms: not the mainline port's driver's way (a record lifts a finger there, and nothing else): a way to the home
		 * screen while the records that say a finger up are not read */
		bool ending = gesture;

		say("nvt: no report with a finger in it for %u ms with a finger down (nvt_lift_ms=%u): every finger up, where it was\n",
		    (unsigned)((now - last_finger_us) / 1000), lift_ms);
		release();
		seen.timed_ups++;
		down = false;
		if (ending) {
			trace_due = silent_said ? 0 : TRACE_LIFT_MS;    /* (what the chip gave at the gesture's end is already said if the silence was) */
		}
	}
	latched = false;
	pending = line_pending(&latched);
	if (!down && !test_window && !pending && tick % (latch_asked ? IDLE_LOOKS_LATCHED : IDLE_LOOKS) != 0) {
		return true;
	}
	seen.looks++;
	waited.latched = waited.latched || latched;
	look_begin(pending);
	if (pending && !latched && latch_armed) {
		/* the line is high: the edge that raised it is this look's, cleared before the read, so that one coming while the chip
		 * is read stays latched for the next look. (Until 2026-12-17 it stayed: the look after the read found it and read the
		 * chip a second time for the same report -- 1575 of 2816 "rises" in run 724 were it.) */
		wr(GPIO_INTR_STATUS(PIN_INT), 0);
	}
	now = now_us();
	got = regs_read(NVT_REG_EVENT, data, sizeof(data));
	seen.read_us += now_us() - now;
	now = now_us();
	answered = got;
	if (got && down_mask != 0 && gesture && !silent_said && now - last_finger_us >= TRACE_SILENT_US) {
		silent_said = true;           /* the chip has said nothing of the finger for a while (no report with one in it, or nothing pending):
		                              * what it gave before is said */
		trace_due = TRACE_QUIET;
	}
	if (!got) {
		seen.bad++;
		seen.reads_failed++;
		trouble.last_failure_us = now;
		if (seen.bad <= 4) {
			say("nvt: the chip does not answer its event buffer: %s\n", failed);
		}
		if (down && now - trouble.last_good_us >= LIFT_US) {
			say("nvt: nothing believable for %u ms with a finger down: lifted\n", (unsigned)((now - trouble.last_good_us) / 1000));
			release();
		}
		if (++trouble.failures >= TROUBLE_LOOKS) {
			release();
			say("nvt: %u looks in a row the chip has not answered (%u reads failed in all); resets made for that before: %u of %u\n",
			    trouble.failures, seen.reads_failed, trouble.resets, TROUBLE_RESETS);
			if (trouble.resets++ >= TROUBLE_RESETS) {
				again = false;
				goto kept;
			}
			reset_pulse();
			if (!reset_state_wait("the pin's reset", RESET_READY_TRIES) && !(reset_command() && reset_state_wait("the reset command", RESET_STATE_TRIES))) {
				again = false;
				goto kept;
			}
			if (!event_page_again("the reset for its trouble")) {
				again = false;         /* (the chip is up, but on another page: nothing would be read that is a report) */
				goto kept;
			}
			trouble.failures = 0;
		}
		goto kept;
	}
	if (!nvt_decode(data, sizeof(data), contacts, panel_x, panel_y, &frame, &whole)) {
		seen.idle++;                  /* nothing pending: the chip's to say when there is */
		for (unsigned i = 0; i < sizeof(data); i++) {
			ones = ones && data[i] == 0xff;
		}
		kind = ones ? LOOK_NOTHING : LOOK_NOT_ONE;
		goto kept;
	}
	heard(now);
	seen.reports++;
	seen.whole += whole;
	for (unsigned i = 0; i < contacts; i++) {
		fingers = fingers || frame.event[i] != 0;
	}
	if (fingers) {
		seen.finger_frames++;
		if (trace && seen.frames_said < 4) {
			seen.frames_said++;
			say_frame(data, whole);
		}
		last_finger_us = now;
	}
	report(&frame, contacts);
	kind = fingers ? LOOK_FINGERS : LOOK_NO_FINGER;
	if (tick % (60 * 1000 / POLL_MS) == 0) {
		say("nvt: so far %u reports in %u looks (%u with nothing pending, %u reads failed), %u finger positions, %u records saying a "
		    "finger up; the interrupt line reads %s\n", seen.reports, seen.looks, seen.idle, seen.reads_failed, seen.positions, seen.ups,
		    gpio_get(PIN_INT) ? "high" : "low");
	}
kept:
	look_kept(kind, data, fingers ? &frame : NULL, whole);
	return again;
}

/*
 * The chip's line waited for, with a finger down, after a read the chip answered: from LINE_GAP_US after it (the chip lowers its
 * line after its read) the line is looked at until it is high -- the chip's interrupt, seen -- or the wait's time has gone
 * by: then the chip is read all the same (line_wait()'s caller).
 *
 * nvt_wait=0: the line looked at every LINE_STEP_US, and none of this time slept: a core spun for it while a finger is down,
 * as the bus's own hand-driven bits spin one for every read (i2c_gpio.h) -- the way until 2026-12-17. The wait is
 * LINE_WAIT_FAST_US by the fast bus (2 ms: a read every 2.3 ms and this) and LINE_WAIT_US by the slow one, and a read after
 * every one of them: of a gesture's every report three reads, two of them the one before's (runs 723 and 724).
 *
 * nvt_wait=1 and 2: asleep, in steps of LINE_SLEEP_US with the line and its latch looked at between (1), or the same steps cut
 * short by the line's interrupt (2: line_irq_attach()) -- the mainline port's driver is woken the same way at the chip's edge;
 * the steps stay under it, for an interrupt that does not come is to cost half a millisecond and no more (749 could not make
 * the chip's edge without a finger, so the interrupt is proven on the model and not on the glass).
 * With the edges latched no rise is missed by sleeping, so the read made without one is the safety one, after LINE_WAIT_US:
 * a chip whose line stopped rising is still read eight times a second, and a finger's lift record is read at its edge like
 * every report. The read itself is the same (a core spun for it, 2.2 ms by the fast way): a third of a core at the chip's
 * 144 reports a second, where the spinning took one whole.
 *
 * On the run's way out: nothing.
 */
static uint32_t wait_kind = 2;            /* nvt_wait=N (hakios_nvt_init()): 0 spun as before; 1 asleep in steps; 2 asleep until the interrupt */
static bool irq_attached, irq_on;         /* the pin controller's interrupt is this driver's; and the thread is slept on it */
static uint32_t irq_arrived;              /* the handler's count */
static uint32_t irq_foreign;              /* in a row: with nothing of this pin's (another pin's detector is enabled) */

extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
extern void gic_v3_spi_mask(uint32_t intid);
extern void gic_v3_spi_unmask(uint32_t intid);
extern void gic_v3_spi_detach(uint32_t intid);
extern uint64_t gic_v3_spi_count(uint32_t intid);

/* In interrupt context: the interrupt masked (level-triggered: quiet until the thread waits again), the thread woken. */
static void
line_interrupt(__unused void *context, uint32_t intid)
{
	gic_v3_spi_mask(intid);
	__atomic_add_fetch(&irq_arrived, 1u, __ATOMIC_RELAXED);
	thread_wakeup((event_t)&irq_arrived);
}

/* The detector's enable and target set, the interrupt taken: from here the pin's rising edges wake the thread */
static bool
line_irq_attach(void)
{
	kern_return_t kr;
	uint32_t cfg;

	if ((kr = gic_v3_spi_attach(TLMM_SUMMARY_SPI, false, line_interrupt, NULL)) != KERN_SUCCESS) {
		say("nvt: the pin controller's interrupt (SPI %u) cannot be taken (%d): the thread sleeps in steps instead\n", TLMM_SUMMARY_SPI, kr);
		return false;
	}
	irq_attached = true;
	cfg = rd(GPIO_INTR_CFG(PIN_INT));
	wr(GPIO_INTR_CFG(PIN_INT), (cfg & ~INTR_TARGET_MASK) | INTR_TARGET(3) | INTR_ENABLE);
	gic_v3_spi_mask(TLMM_SUMMARY_SPI);         /* (the taking lets it in: masked until the thread waits) */
	irq_on = true;
	say("nvt: the line's rising edges raise the pin controller's interrupt from here (the detector 0x%x, SPI %u, level): the thread "
	    "sleeps until one comes\n", rd(GPIO_INTR_CFG(PIN_INT)), TLMM_SUMMARY_SPI);
	return true;
}

/* Let go of: said once, with what came of it. The thread sleeps in steps from here (as nvt_wait=1). */
static void
line_irq_off(const char *why)
{
	if (!irq_on) {
		return;
	}
	irq_on = false;
	gic_v3_spi_mask(TLMM_SUMMARY_SPI);
	say("nvt: the line's interrupt is not slept on any more (%s): the thread sleeps in steps of %u us instead\n", why, LINE_SLEEP_US);
}

static void
line_irq_release(void)
{
	if (irq_attached) {
		gic_v3_spi_detach(TLMM_SUMMARY_SPI);
		irq_attached = false;
		irq_on = false;
	}
}

/*
 * The thread asleep until the chip's line rises or UNTIL (us) at most; with STEP_US not 0, looked at every so often on the way
 * (the line and its latch: no more than a step's late, whatever becomes of the interrupt). False: the time gone by, and nothing of
 * the line's. True: the line high or its edge latched -- looked at, not cleared: the look that reads clears (poll_once()).
 */
static bool
line_sleep(uint64_t until, uint32_t step_us)
{
	uint64_t now, at, limit;
	uint32_t before;
	uint64_t began = now_us();

	while (!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST) && (now = now_us()) < until) {
		limit = step_us != 0 && until - now > step_us ? now + step_us : until;
		if (!irq_on) {
			sleep_us((uint32_t)(limit - now));
			if (line_up()) {
				goto up;
			}
			continue;
		}
		nanoseconds_to_absolutetime((limit - now) * NSEC_PER_USEC, &at);
		assert_wait_deadline((event_t)&irq_arrived, THREAD_UNINT, mach_absolute_time() + at);
		before = __atomic_load_n(&irq_arrived, __ATOMIC_RELAXED);
		gic_v3_spi_unmask(TLMM_SUMMARY_SPI);     /* from here an edge interrupts: its handler masks, and wakes this thread */
		if (__atomic_load_n(&irq_arrived, __ATOMIC_RELAXED) != before) {
			/* (one came between the look and the waiting: the handler has it masked; not slept for) */
			clear_wait(current_thread(), THREAD_AWAKENED);
		} else {
			thread_block(THREAD_CONTINUE_NULL);
			gic_v3_spi_mask(TLMM_SUMMARY_SPI);   /* (the time gone by: nobody masked it) */
		}
		if (line_up()) {
			goto up;
		}
		if (__atomic_load_n(&irq_arrived, __ATOMIC_RELAXED) != before) {
			/* the pin controller's interrupt with nothing of this pin's: another pin's detector is enabled */
			seen.irq_foreign++;
			if (++irq_foreign >= IRQ_FOREIGN_MOST) {
				line_irq_off("another pin raised the pin controller's interrupt four times in a row");
			}
		}
	}
	seen.wait_us += now_us() - began;
	return false;
up:
	seen.irq_woke++;
	irq_foreign = 0;
	seen.wait_us += now_us() - began;
	return true;
}

/* With nobody down: asleep until the line rises or POLL_MS is gone, as the look every POLL_MS was */
static void
idle_wait(void)
{
	if (wait_kind == 0 || !irq_on) {
		wait_ms(POLL_MS);                   /* (nvt_wait=0: as before; nvt_wait=1: asleep, and the line looked at at the next look) */
		return;
	}
	(void)line_sleep(now_us() + (uint64_t)POLL_MS * 1000, 0);     /* (no steps: a look every POLL_MS, as before; the first touch's edge wakes it) */
}

/*
 * nvt_irq_test=1 (the Alldocube U880, 2026-12-17): what a finger down costs, tried without one -- only the glass has a finger, and
 * no edge can be made from this side: the chip drives its line low when it has nothing to say, and in its reset too (749: held in
 * reset with the pin's pull-up on, its line read 0 for the hundred milliseconds of the test). So a window of 200 looks in which the
 * thread waits after each read as with a finger down, and none is: its looks, the time reading and waiting, and the line's
 * interrupt's count said at its end. (Without an edge every wait runs its 8 ms out, and every read finds nothing pending: a
 * finger down costs more than the window says by the edges' reads alone.)
 */
static uint32_t irq_test;                /* nvt_irq_test=N */
static struct { uint64_t began, read_us, wait_us; uint32_t looks, vain, woke; } test;    /* the window's, from its first look */

static void
line_wait(void)
{
	uint64_t start = now_us(), until;
	bool risen = false;

	waited.made = true;
	waited.risen = false;
	waited.latched = false;
	if (__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		waited.us = 0;
		return;
	}
	spin_us(LINE_GAP_US);
	until = start + (i2c_gpio_fast ? LINE_WAIT_FAST_US : LINE_WAIT_US);
	if (wait_kind != 0 && latch_armed) {
		until = start + LINE_WAIT_US;         /* the safety read (above) */
	}
	for (;;) {
		if (line_pending(&waited.latched)) {
			risen = true;
			break;
		}
		if (__atomic_load_n(&leaving, __ATOMIC_SEQ_CST) || now_us() >= until) {
			break;
		}
		if (wait_kind == 0) {
			spin_us(LINE_STEP_US);
		} else if (line_sleep(until, LINE_SLEEP_US)) {
			continue;                          /* (the line up: said so by line_pending() at the loop's head) */
		}
	}
	waited.us = (uint32_t)(now_us() - start);
	waited.risen = risen;
	if (!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST)) {
		seen.line_rise += risen;
		seen.line_vain += !risen;
	}
}

static void
nvt_thread(__unused void *parameter, __unused wait_result_t result)
{
	enum bring_up made;

	tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
	if (tlmm == 0) {
		say("nvt: the pins could not be mapped\n");
		thread_terminate(current_thread());
		return;
	}
	if (SUPPLIED) {
		rsc = ml_io_map(RSC_PHYS, RSC_SIZE);
		cmd_db = ml_io_map_wcomb(CMD_DB_PHYS, CMD_DB_SIZE);
		if (rsc == 0 || cmd_db == 0) {
			say("nvt: RPMh or its command database could not be mapped\n");
		}
	}
	if (looking_only) {
		if (begin()) {
			look();
			done();
		}
		thread_terminate(current_thread());
		return;
	}
	if (!begin()) {
		thread_terminate(current_thread());
		return;
	}
	if (firmware_asked != 0 && WIRED->firmware != NULL) {
		firmware_load();
	}
	made = bring_up();
#ifndef HAKIOS_MMIO_TEST
	if (scan_asked == 28 || scan_asked == 29) {
		intfs_probed();                   /* (after everything else: one of their reads may be the end of the run) */
		registers_probed();
	}
#endif
	if (made != READY) {
		if (made == STEPS_MADE) {
			say("nvt: stopping here (nvt_steps=%u)\n", steps);
		} else {
			say("nvt: touch screen unavailable\n");
		}
		pins_back();
		done();
		thread_terminate(current_thread());
		return;
	}
	done();
	bus_fast();
	line_latch_arm();
	if (wait_kind == 2) {
		(void)line_irq_attach();
	}
	say("nvt: step 5: touch screen ready, %u x %u, %u fingers, read at 0x%02x; a look every %u ms, and with a finger down at the rise of "
	    "the chip's line, every report whole (%u bytes)%s; the line %s\n",
	    panel_x, panel_y, contacts, data_address, POLL_MS, NVT_FRAME_BYTES, all_slots ? " (nvt_all_slots=1)" : "",
	    wait_kind == 0 ? "waited for spinning (nvt_wait=0)" : irq_on ? "an interrupt: the thread asleep until it rises (nvt_wait=2)" :
	    "looked at between sleeps of half a millisecond (nvt_wait=1)");
	trouble.last_good_us = now_us();
	last_finger_us = trouble.last_good_us;
	for (unsigned tick = 1; begin(); tick++) {
		bool window = irq_test != 0 && tick >= IRQ_TEST_WINDOW_FIRST && tick < IRQ_TEST_WINDOW_LAST;      /* nvt_irq_test=1's */
		bool again;

		test_window = window;              /* (read at every look in it, as with a finger down) */
		if (window && tick == IRQ_TEST_WINDOW_FIRST) {
			test.began = now_us();
			test.looks = seen.looks;
			test.read_us = seen.read_us;
			test.wait_us = seen.wait_us;
			test.vain = seen.line_vain;
			test.woke = seen.irq_woke;
		}
		again = poll_once(tick);
		done();
		if (!__atomic_load_n(&leaving, __ATOMIC_SEQ_CST) && trace_due != 0 && (down_mask == 0 || trace_due == TRACE_QUIET)) {
			say_trace();                  /* (a gesture's end: said before the next look, the fingers all up -- or the while without them) */
		}
		if (!again) {
			release();
			say("nvt: stopped: the chip does not come back\n");
			line_irq_release();
			pins_back();
			break;
		}
		if (down_mask != 0 && answered) {
			line_wait();                  /* a finger is down: the chip is read at the rise of its line, as the mainline port's driver reads it */
		} else if (window) {
			/* nvt_irq_test=1: the thread waits as with a finger down, with none down, for a window of looks */
			line_wait();
			if (tick + 1 == IRQ_TEST_WINDOW_LAST) {
				uint64_t ended = now_us();

				say("nvt: nvt_irq_test=1: %u looks in %llu ms with the thread waiting as with a finger down and none down: the chip read "
				    "for %llu ms (%u reads after a wait in vain), %llu ms waiting, %u of the waits ended at an edge; the line's interrupt came "
				    "%u times in all, %u of another pin's\n", seen.looks - test.looks, (ended - test.began) / 1000,
				    (seen.read_us - test.read_us) / 1000, seen.line_vain - test.vain, (seen.wait_us - test.wait_us) / 1000,
				    seen.irq_woke - test.woke, __atomic_load_n(&irq_arrived, __ATOMIC_RELAXED), seen.irq_foreign);
			}
		} else {
			waited.made = false;
			idle_wait();
		}
	}
	/* (or the run's end has the chip: hakios_nvt_quiesce() puts the pins back) */
	thread_terminate(current_thread());
}

void
hakios_nvt_init(void)
{
	const struct hakios_board *b = hakios_board();
	int32_t enabled = 0, forced = 0;
	thread_t thread;
	uint32_t asked = 0;

	/* boot-arg touchscreen=1: the chip started, its touches posted to /dev/hakios-touch; touchscreen=-1: only looked at */
	if (!PE_parse_boot_argn("touchscreen", &enabled, sizeof(enabled)) || !enabled) {
		return;
	}
	looking_only = enabled == -1;
	/* (called only on a board that lists "touch-nvt": bsd/dev/board/drivers.c) */
	if (b == NULL || b->pins.tlmm == 0) {
		say("nvt: disabled: the SoC file does not say where the pins are (pins { })\n");
		return;
	}
	if (WIRED->sda == WIRED->scl || WIRED->address == 0 || WIRED->interrupt == WIRED->reset) {
		say("nvt: disabled: the board file does not say how the controller is wired (touch-i2c { })\n");
		return;
	}
	contacts = WIRED->contacts;
	panel_x = WIRED->max_x;
	panel_y = WIRED->max_y;
	if (contacts == 0 || contacts > NVT_CONTACTS || panel_x == 0 || panel_y == 0 || panel_x > NVT_COORDINATE_MAX ||
	    panel_y > NVT_COORDINATE_MAX) {
		say("nvt: disabled: touch-i2c { } contacts %u and coordinates %u x %u: 1 to %u fingers, and coordinates of 1 to %u, "
		    "are what a report can say\n", contacts, panel_x, panel_y, NVT_CONTACTS, NVT_COORDINATE_MAX);
		return;
	}
	i2c_bus.sda = PIN_SDA;
	i2c_bus.scl = PIN_SCL;
	/*
	 * touch_flip=N: bit 0 mirrors the touches left to right, bit 1 top to bottom.
	 * nvt_trace=1: the first 40 touches' positions as the controller gives them, in the log.
	 * nvt_all_slots=1: kept, and nothing more is done for it: every record is read at every look.
	 * nvt_lift_ms=N: with a finger down and no report with a finger in it for N ms, every finger is said up where it was (0: never -- the
	 *           mainline port's driver's way, a record alone lifts a finger). For the Alldocube U880 while its swipes' last records
	 *           were not read (2026-12-06); the trace says what the chip gave.
	 * nvt_i2c_khz=N: the reports read by the hand's fast way at that clock (400 at most), when the data line rises fast enough for it
	 *           and the chip's information reads the same at it as at 100 kHz -- as mainline's card for this tablet runs the bus
	 *           (400 kHz). 0, the default: the slow way.
	 * nvt_latch=1: the rising edges of the chip's line latched by the pin's interrupt detector (routed nowhere), so that an edge
	 *           narrower than a look at the line, or one that comes while a report is read, is not missed; a latched edge is
	 *           what the line high is. (0: the line alone; with nvt_wait=1 or 2 the latch is on whatever is given, as the sleeping
	 *           between the looks needs it.)
	 * nvt_wait=N: how the chip's line is waited for after a read (line_wait()). 0, the way until 2026-12-17: spun on, the line
	 *           looked at every 20 us, and the chip read all the same after 2 ms by the fast bus without a rise (8 by the slow):
	 *           a core for as long as a finger is down, and three reads of a gesture's every report, two of them the one
	 *           before's. 1: the thread asleep in steps of 500 us, the line looked at between; with the edges latched, read all
	 *           the same after 8 ms only (the safety read: no rise is missed by sleeping then). 2, the default: the pin's
	 *           detector routes the line's rising edge to the processor as the pin controller's one interrupt (SPI 208), and
	 *           the thread sleeps until it comes, as the mainline port's driver is woken at the chip's interrupt -- in steps
	 *           of half a millisecond under it, that an interrupt not coming cost no more than one --; the safety read after
	 *           8 ms as with 1. The read itself is as before, a core spun for it: 2.2 ms at every edge.
	 * nvt_irq_test=1: a window of 200 looks, from the 30th after step 5, in which the thread waits as with a finger down
	 *           and none is, its looks, the time reading the chip and waiting, and the line's interrupt's count said at the
	 *           end: what a finger down costs, tried without one (no edge can be made from this side: the chip drives its
	 *           line low when it has nothing to say, in its reset too). Reads nothing, as no look does with nothing pending.
	 * nvt_steps=N: the bring-up stops after its first N steps (this file's head).
	 * nvt_wait_ms=N: how long the chip is asked after its first reset, its lines untouched meanwhile (20000).
	 * nvt_fw=N: the chip's firmware, when the board's touch-i2c { } names its file in the small image's fw/: 1 the chip's
	 *           flash asked what it holds through its boot loader, the file written when it is not the file's; 2 written
	 *           whatever it holds; 3 only the chip's id asked, as its driver's probe asks it, and nothing written; 4
	 *           its checksums and then its id asked, and nothing written whatever they say (the chip is taken as it
	 *           boots without this argument).
	 * nvt_scan=28 (the Alldocube U880, TEMPORARY): the panel re-initialised before the chip's bring-up, the mainline
	 *           port's way (the display controller's interfaces stopped, the panel off and on, its init -- the boot loader's
	 *           own sequence, from its own file for the panel --, the interfaces on again; nothing reset), then the chip
	 *           asked after its reset, with Android's driver's own first words (woken_asked()). With it: nvt_dsi_hs=1 the init in high speed,
	 *           nvt_dsi_reset=1 the controllers soft-reset once the interfaces are stopped (what leaves the lanes in stop),
	 *           nvt_dsi_read=0 the panel's 0x0a not read, nvt_dsi_lane=1 the PHYs' lanes asked for again,
	 *           nvt_dsi_video_ctrl=N the controllers' CTRL with the video on (else as found).
	 *   nvt_scan=29 with nvt_video_restart=N: the links' video restarted alone, the panel as the boot loader left it -- 1 the
	 *           display controller's interfaces, 2 the controllers' video bit, 3 both, 4 both with the controllers
	 *           soft-reset: how it was found which step the lanes do not take (2026-12-05).
 */
	PE_parse_boot_argn("touch_flip", &flip, sizeof(flip));
	PE_parse_boot_argn("nvt_wait_ms", &first_wait_ms, sizeof(first_wait_ms));
	PE_parse_boot_argn("nvt_trace", &trace, sizeof(trace));
	PE_parse_boot_argn("nvt_all_slots", &forced, sizeof(forced));
	all_slots = forced != 0;
	PE_parse_boot_argn("nvt_lift_ms", &lift_ms, sizeof(lift_ms));
	PE_parse_boot_argn("nvt_i2c_khz", &bus_khz, sizeof(bus_khz));
	PE_parse_boot_argn("nvt_latch", &forced, sizeof(forced));
	latch_asked = forced != 0;
	if (PE_parse_boot_argn("nvt_wait", &asked, sizeof(asked))) {
		wait_kind = asked <= 2 ? asked : 2;     /* (without the argument: 2) */
	}
	if (wait_kind != 0) {
		latch_asked = true;                 /* (the edges are latched between the sleeps, as the interrupt's detector does it) */
	}
	PE_parse_boot_argn("nvt_irq_test", &irq_test, sizeof(irq_test));
	PE_parse_boot_argn("nvt_steps", &steps, sizeof(steps));
	PE_parse_boot_argn("nvt_fw", &firmware_asked, sizeof(firmware_asked));
	PE_parse_boot_argn("nvt_int", &int_at_power, sizeof(int_at_power));
	settle_ms = SUPPLY_SETTLE_MS;
	analog_mv = WIRED->analog_mv;
	PE_parse_boot_argn("nvt_settle_ms", &settle_ms, sizeof(settle_ms));
	PE_parse_boot_argn("nvt_mv", &analog_mv, sizeof(analog_mv));
	PE_parse_boot_argn("nvt_porz_ms", &porz_ms, sizeof(porz_ms));
	PE_parse_boot_argn("nvt_porz_hold_ms", &porz_hold_ms, sizeof(porz_hold_ms));
#ifndef HAKIOS_MMIO_TEST
	PE_parse_boot_argn("nvt_pmic_snoop", &pmic_snoop, sizeof(pmic_snoop));
	PE_parse_boot_argn("nvt_scan", &scan_asked, sizeof(scan_asked));
	PE_parse_boot_argn("nvt_drain_ms", &drain_ms, sizeof(drain_ms));
	PE_parse_boot_argn("nvt_panel_off_ms", &panel_off_ms, sizeof(panel_off_ms));
	PE_parse_boot_argn("nvt_stretch", &stretch_most, sizeof(stretch_most));         /* (the Alldocube U880, 2026-12-05) */
	i2c_gpio_stretch_most = stretch_most;
	{
		int32_t asked = 0;             /* (each on its own: an argument left out is 0, not the one before's value) */

		PE_parse_boot_argn("nvt_dsi_hs", &asked, sizeof(asked));
		dsi_low_power = asked == 0;     /* the stock and the port send the init in low power: nvt_dsi_hs=1 tries high speed */
		asked = 0;
		PE_parse_boot_argn("nvt_dsi_reset", &asked, sizeof(asked));
		dsi_reset_links = asked != 0;   /* nvt_dsi_reset=1: the controllers soft-reset once the interfaces are stopped -- what
		                                 * leaves the lanes in stop on the boot loader's PHY (runs 8 to 11 and 15 of 2026-12-05) */
		asked = 0;
		PE_parse_boot_argn("nvt_dsi_read", &asked, sizeof(asked));
		dsi_reads = asked == 0;         /* nvt_dsi_read=0: the panel's 0x0a not read */
		asked = 0;
		PE_parse_boot_argn("nvt_dsi_lane", &asked, sizeof(asked));
		dsi_lanes_asked = asked != 0;   /* nvt_dsi_lane=1: the PHYs' lanes asked for again once the interfaces are stopped */
		asked = 0;
		PE_parse_boot_argn("nvt_video_restart", &restart_kind, sizeof(restart_kind));   /* (nvt_scan=29) */
		PE_parse_boot_argn("nvt_dsi_video_ctrl", &dsi_video_ctrl, sizeof(dsi_video_ctrl));
	}
#endif
	if (steps == 0) {
		say("nvt: nvt_steps=0: nothing is done\n");
		return;
	}
	__atomic_store_n(&started, true, __ATOMIC_SEQ_CST);
	if (kernel_thread_start(nvt_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		__atomic_store_n(&started, false, __ATOMIC_SEQ_CST);
		say("nvt: cannot start the touch screen's thread\n");
	}
}

/*
 * At the run's end and on a panic's way out (osfmk/arm64/loader_return.c): no more polling, a transaction cut off in
 * its middle ended and the bus's pins given back, and the pins this driver configured as they were found. Spins, with
 * interrupts off, a bounded time.
 */
void
hakios_nvt_quiesce(void)
{
	unsigned clocks = 0;

	if (!__atomic_load_n(&started, __ATOMIC_SEQ_CST)) {
		return;
	}
	__atomic_store_n(&leaving, true, __ATOMIC_SEQ_CST);
	thread_wakeup((event_t)&irq_arrived);  /* (asleep on the line's interrupt: woken now, to see `leaving') */
	for (unsigned i = 0; i < 100 && __atomic_load_n(&busy, __ATOMIC_SEQ_CST); i++) {
		spin_us(1000);                  /* (the thread finishing a transaction: 100 ms at most, a stopped core's never ends) */
	}
	line_irq_release();
	if (tlmm == 0) {
		return;                         /* (the thread never came as far as the pins) */
	}
	if (__atomic_load_n(&on_bus, __ATOMIC_SEQ_CST)) {
		/* the thread stopped in the middle of a transaction, or of taking the pins: ended, the pins as the run found them */
		i2c_gpio_stop(&i2c_bus);
		bus_give_back();
		if (!i2c_gpio_level(PIN_SDA) || !i2c_gpio_level(PIN_SCL)) {
			/* a chip cut off in a byte it was sending holds the data line down until it has sent it: clocked free */
			bool came_back = i2c_gpio_unwedge(&i2c_bus, &clocks);

			bus_give_back();
			if (came_back) {
				say("nvt: at the run's end: a transfer cut off: the bus came back after %u clocks\n", clocks);
			} else {
				say("nvt: at the run's end: a transfer cut off: THE I2C BUS IS NOT AT REST (gpio%u reads %u, gpio%u reads %u)\n",
				    PIN_SDA, i2c_gpio_level(PIN_SDA), PIN_SCL, i2c_gpio_level(PIN_SCL));
			}
		} else {
			say("nvt: at the run's end: a transfer cut off: ended, the bus at rest\n");
		}
	}
	if (__atomic_load_n(&configured, __ATOMIC_SEQ_CST)) {
		say("nvt: at the run's end: %u reports in %u looks (%u with nothing pending, %u reads failed); %u finger positions in %u reports; "
		    "%u fingers lifted (%u by their records, %u by reports without them), nvt_lift_ms %u; %u reads begun at the line's rise (%u "
		    "seen by the latch alone), %u after a wait in vain; the trace said %u times; %u of the reports with their checksum whole\n",
		    seen.reports, seen.looks, seen.idle, seen.reads_failed, seen.positions, seen.finger_frames, seen.ups, seen.ups - seen.absences,
		    seen.absences, seen.timed_ups, seen.line_rise, seen.line_latched, seen.line_vain, seen.traces, seen.whole);
		say("nvt: at the run's end: the line's interrupt came %u times (%u of another pin's), %u waits ended at an edge; %llu ms spent "
		    "reading the chip, %llu ms waiting for its line\n", __atomic_load_n(&irq_arrived, __ATOMIC_RELAXED), seen.irq_foreign, seen.irq_woke,
		    seen.read_us / 1000, seen.wait_us / 1000);
	}
	pins_back();
}
