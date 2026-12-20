/*
 * The run's black box: how far the way back to the loader went, and what a panic said, kept where a reset does not lose
 * them -- a few bytes of a PMIC's SDAM (Serial Device Access Module), over the SPMI bus.
 *
 * (hakios on the Alldocube U880, 2026-12-13, run 547) A way out that hangs with the interrupts off -- the quiesces, one
 * processor, the others stopped -- is the end of everything that could tell of it: the dead-man's account of the way out's
 * thread wants a processor that still takes timer calls, logsend is a process, and the kernel's log reaches the loader only
 * when the return is made. The hypervisor's watchdog resets the tablet, to Android, and the log goes with the reset: the
 * loader's logdump partition still held the run before. What survives a reset is a PMIC's own bytes: an SDAM keeps them while
 * the PMIC has power (Android shows each as a nvmem device, "spmi_sdamN"), and a byte is written with no lock and no sleep, in
 * some tens of microseconds -- so it can be done between two quiesces, and by the one processor that is left.
 *
 * The record, 64 bytes from the SDAM's 0x40 (RECORD_AT: its first eight are the PMIC's own, made anew at each start):
 *    0  'K': a record of ours (anything else: the bytes are nobody's)
 *    1  1: the record's kind
 *    2  the run's number (one more at each start that finds a record: the last run's is told from an older one's)
 *    3  the microphone's thread: its last turn (drivers/board/mic_reach.c: 0xD1 to 0xD6); 0 before any
 *    4  the way out's early steps: the last one begun (1 to 8), 9: the quiesces were begun. (2026-12-13, runs 554 to 583: not
 *       kept from one run to the next -- it reads 4 at every start, whatever was written to it and read back the run before; a
 *       part of a step is noted in the tenth byte as well, the microphone's thread's turn in the third)
 *    5  ... and the last one that ended
 *    6  the quiesces: the last one begun (1 to 28), 0xfe: the jump to the loader was made
 *    7  ... and the last one that ended
 *    8  0, or 1 where the way out was a panic's
 *    9  the processor a panic was on
 *   10  a part of an early step: the last one begun (the seventh's, drivers/board/adsp.c: 71 to 79, 0xA1, 0xA2, 0xB5 to 0xBC)
 *   11 on   what a panic said (the first bytes of its buffer), ended by 0.
 *
 * (2026-12-13, runs 585 and 587) Of the bytes past the tenth none is kept from one run to the next, and the fourth is not
 * either: at every start they read what nobody of ours wrote (the fourth 4, as every SDAM of this PMIC's does; the eleventh
 * 0x5a; the marks run 586 made of the microphone's thread were gone at 587's start). What must survive a reset is in
 * the first eleven bytes, the fourth excepted: a part of a step in the tenth, the microphone's thread's turn in the third.
 *
 * Nothing is written unless boot-arg blackbox=ID names the SDAM (ID: the slave << 8 | the peripheral, as the arbiter's
 * table has it: 0x074 is sdam@7400 of the PMIC at slave 0): the stock's device tree names most SDAMs with nothing using
 * them, but which the firmware keeps to itself it does not say. What the SDAMs hold is read and said at every start, and
 * what the record holds is read in the run after the one that did not come back. (2026-12-13, run 553: a record written over the first eight bytes was not there in the
 * next run.)
 */
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/systm.h>

#include "kernel.h"
#include "board.h"
#include "log.h"

static bool leaving;
static bool kept;                  /* the record is kept in this run (boot-arg blackbox=ID) */

HAKIOS_DEFINE_SAY(!leaving && ml_get_interrupts_enabled())

#include "mmio.h"
#include "time.h"
#include "spmi.h"

static struct hakios_spmi arb;
static uint16_t channel;           /* the SDAM's channel of the arbiter */
static vm_offset_t writing;        /* ... its registers for writing, mapped (the record's only) */
static unsigned run;               /* the run's number: the last one's and one */
static uint8_t written[4];        /* what each of the four step bytes was last written in this run */

#define RECORD_BYTES       64
/*
 * Where the record is, from the SDAM's first byte. Not the first eight: those are the peripheral's own (every SDAM reads "00 01 00 00 2e 01
 * 00 00" there, and read the same in run 553 after run 552 had written its record over them -- they are made anew at each start).
 */
#define RECORD_AT           0x40
#define RECORD_MAGIC       0x4b    /* 'K' */
#define RECORD_KIND        1
#define NOTE_PART          10      /* the tenth byte: a part of an early step, the last one begun */
#define NOTE_MIC           3       /* the third: the microphone's thread, its last turn */
#define TEXT_AT            11
#define TEXT_BYTES         (RECORD_BYTES - TEXT_AT)
#define STEP_NONE          0
#define STEP_QUIESCES      9
#define STEP_JUMPED        0xfe

/* The SDAMs the stock's device tree of the Alldocube U880 names with nothing using them (the PMIC at slave 0, and the one
 * at slave 7): what they hold is said at each start, eight bytes of each */
static const uint16_t named[] = { 0x074, 0x075, 0x07c, 0x07d, 0x084, 0x085, 0x098, 0x09d, 0x0a0, 0x0a4, 0x770, 0x771, 0x772, 0x773 };

/*
 * The bus, one transfer at a time while the system runs; at the run's end the others are stopped, perhaps holding it, and
 * nothing is taken. A read's waits first while the controller of bluetooth { } is on its ROM (hakios_spmi_lock_quiet()).
 */
static void
bus(bool take, bool reading)
{
	if (leaving) {
		return;
	}
	if (take) {
		if (reading) {
			hakios_spmi_lock_quiet();
		} else {
			hakios_spmi_lock();
		}
	} else {
		hakios_spmi_unlock();
	}
}

static bool
channel_of(uint16_t id)
{
	for (uint32_t n = 0; n < arb.channels && n < ARB_MAX_CHANNELS_V7; n++) {
		uint32_t map = hakios_spmi_channel_map(&arb, n);

		if (map != 0 && SPMI_ID_OF(map) == id) {
			channel = (uint16_t)n;
			return true;
		}
	}
	return false;
}

/* `count' registers of the SDAM at `reg' (its own address): NULL, or what went wrong */
static const char *
peek(uint8_t reg, uint8_t *bytes, uint32_t count)
{
	return hakios_spmi_read(hakios_spmi_observer(&arb, channel), reg, bytes, count);
}

/* the record's byte `reg': read, and written (only the record's channel is mapped for writing) */
static const char *
get(uint8_t reg, uint8_t *bytes, uint32_t count)
{
	return peek((uint8_t)(RECORD_AT + reg), bytes, count);
}

static const char *
put(uint8_t reg, uint8_t value)
{
	const char *problem = NULL;

	/*
	 * (2026-12-13, run 555) Written, and read back: a byte of the record that does not read as written is written again, at most
	 * four times, a millisecond apart -- the arbiter drops a transfer now and then (the torch driver's), and in run 555 the
	 * record's fourth byte kept "4" through the marks of 5, 6, 7 and 8, each said in the log as made, while its fifth took its 8.
	 * This did not cure that: the fourth byte has read 4 at every start from 554's on, whatever was written to it and read
	 * back the run before (run 583's marks: 8, and 71 to 79) -- who writes it, or why it is not kept, is not known; the other
	 * bytes are. hakios_blackbox_mark() says when a byte does not hold what was written to it in the same run.
	 */
	for (int tries = 0; tries < 4; tries++) {
		uint8_t back = 0xff;

		problem = hakios_spmi_write(writing, (uint8_t)(RECORD_AT + reg), value);
		if (problem == NULL && (problem = peek((uint8_t)(RECORD_AT + reg), &back, 1)) == NULL) {
			if (back == value) {
				return NULL;
			}
			problem = "written, but it reads back otherwise";
		}
		hakios_wait_ms(1, leaving);
	}
	return problem;
}

/* a byte of the record as a letter for the log, or 0 where the text ends */
static char
letter(uint8_t byte)
{
	return byte == 0 ? '\0' : byte >= ' ' && byte < 0x7f ? (char)byte : byte == '\n' || byte == '\t' ? ' ' : '?';
}

/* The record for the log: where the way out stopped, and what a panic said */
static void
show(const char *when, const uint8_t *record)
{
	char text[TEXT_BYTES + 1];
	unsigned n;

	for (n = 0; n < TEXT_BYTES && (text[n] = letter(record[TEXT_AT + n])) != '\0'; n++) {
	}
	if (n < TEXT_BYTES) {
		text[n] = '\0';
	}
	say("black box: %s: run %u; the early steps: the last begun %u, the last over %u; the quiesces: the last begun %u, the last "
	    "over %u%s\n", when, record[2], record[4], record[5], record[6], record[7], record[6] == STEP_JUMPED ?
	    " (the jump to the loader was made)" : "");
	{
		char bytes[3 * 16 + 1];
		int n = 0;

		for (unsigned i = 8; i < 24; i++) {
			n += snprintf(bytes + n, sizeof(bytes) - (size_t)n, "%02x ", record[i]);
		}
		say("black box: %s: its bytes 8 to 23: %s\n", when, bytes);
	}
	if (record[NOTE_PART] != 0 || record[NOTE_MIC] != 0) {
		say("black box: %s: the last part of an early step begun: %u; the microphone's thread: its last turn %u\n", when,
			record[NOTE_PART], record[NOTE_MIC]);
	}
	if (record[8] != 0) {
		say("black box: %s: it was a panic's way out, on cpu %u; the panic said: %s\n", when, record[9], text);
	}
}

void
hakios_blackbox_init(void)
{
	uint8_t bytes[8], record[RECORD_BYTES];
	char line[200];
	uint32_t which = 0;

	(void)PE_parse_boot_argn("blackbox", &which, sizeof(which));
	if (!hakios_spmi_map(&arb)) {
		say("black box: the PMIC arbiter is not mapped (version %#x): nothing is read or written\n", arb.version);
		return;
	}
	/* (what the SDAMs nobody is said to use hold: a blank one is told from one something else writes) */
	for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++) {
		int n;

		if (!channel_of(named[i])) {
			continue;
		}
		uint8_t far[8];

		bus(true, true);
		if (peek(0, bytes, 8) != NULL || peek(RECORD_AT, far, 8) != NULL) {
			bus(false, true);
			say("black box: sdam %#x (channel %u): not read\n", named[i], channel);
			continue;
		}
		n = snprintf(line, sizeof(line), "black box: sdam %#x (channel %u, %s): at 0x00: %02x %02x %02x %02x %02x %02x %02x %02x; at %#x: %02x %02x %02x %02x %02x %02x %02x %02x", named[i],
		    channel, hakios_spmi_channel_owner(&arb, channel) == arb.system ? "ours to write" : "not ours to write", bytes[0],
		    bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7], RECORD_AT, far[0], far[1], far[2], far[3], far[4],
		    far[5], far[6], far[7]);
		bus(false, true);
		if (n > 0) {
			say("%s\n", line);
		}
	}
	if (which == 0) {
		return;                 /* (no record kept in this run) */
	}
	if (!channel_of((uint16_t)which)) {
		say("black box: blackbox=%#x: no channel of the arbiter is that peripheral: the record is not kept\n", which);
		return;
	}
	if (hakios_spmi_channel_owner(&arb, channel) != arb.system || (writing = hakios_spmi_map_write(&arb, channel)) == 0) {
		say("black box: blackbox=%#x: channel %u is not ours to write through: the record is not kept\n", which, channel);
		return;
	}
	run = 0;
	bus(true, true);
	for (unsigned at = 0; at < RECORD_BYTES; at += 8) {
		if (get((uint8_t)at, record + at, 8) != NULL) {
			break;
		}
		if (at + 8 == RECORD_BYTES && record[0] == RECORD_MAGIC && record[1] == RECORD_KIND) {
			show("what the last run that kept one left", record);
			run = (record[2] + 1u) & 0xff;
		}
	}
	bus(false, true);
	/* the record anew: the run's number, the rest nothing yet */
	bus(true, false);
	kept = put(0, RECORD_MAGIC) == NULL && put(1, RECORD_KIND) == NULL && put(2, (uint8_t)run) == NULL && put(3, 0) == NULL &&
	    put(4, STEP_NONE) == NULL && put(5, STEP_NONE) == NULL && put(6, STEP_NONE) == NULL && put(7, STEP_NONE) == NULL &&
	    put(8, 0) == NULL && put(9, 0) == NULL && put(TEXT_AT, 0) == NULL;
	bus(false, false);
	say("black box: %s (sdam %#x, channel %u, from %#x): run %u\n", kept ? "the record is kept" : "NOT KEPT: the SDAM did not take a write",
	    which, channel, RECORD_AT, run);
	/* (read back at once: the writes taken, and found again where they were written) */
	bool same = true;

	memset(record, 0, sizeof(record));
	bus(true, true);
	for (unsigned at = 0; at < RECORD_BYTES && same; at += 8) {
		uint8_t was[8];

		same = get((uint8_t)at, was, 8) == NULL;
		for (unsigned k = 0; k < 8; k++) {
			record[at + k] = was[k];
			if (at + k >= TEXT_AT) {
				continue;           /* (past what is kept: the SDAM's own, whatever it is) */
			}
			uint8_t written = at + k == 0 ? RECORD_MAGIC : at + k == 1 ? RECORD_KIND : at + k == 2 ? (uint8_t)run : 0;

			same = same && was[k] == written;
		}
	}
	bus(false, true);
	say("black box: the record as it reads back: %s\n", same ? "as written" : "NOT AS WRITTEN: its first eight bytes read");
	if (!same) {
		say("black box:   %02x %02x %02x %02x %02x %02x %02x %02x\n", record[0], record[1], record[2], record[3], record[4], record[5],
			record[6], record[7]);
	}
}

/* The run's end: the others are stopped from here on -- no lock is taken again */
void
hakios_blackbox_leave(void)
{
	leaving = true;
}

/*
 * A step of the way out noted: WHERE one of the record's four (4: an early step begun, 5: over, 6: a quiesce begun, 7: over),
 * STEP its number. Nothing when no record is kept. Said as well while the system still runs (the early steps).
 *
 * (2026-12-13) A part of a step begun (WHERE 0, STEP from 0x10 on: the seventh step's parts 71 to 79, 0xA1, 0xA2, 0xB5 and 0xB7,
 * by drivers/board/adsp.c) is noted in the tenth byte as well, and the microphone's thread's turns (0xD1 to 0xD6, by
 * drivers/board/mic_reach.c) in the third: the fourth is not kept from one run to the next. And a byte that does not hold what
 * this run wrote to it last is said: by that it is told whether the fourth is lost in the run or after it.
 */
void
hakios_blackbox_mark(unsigned where, unsigned step)
{
	static const char *const whats[4] = { "an early step begun", "the early step over", "a quiesce begun", "the quiesce over" };

	if (!kept || where > 3) {
		return;
	}
	const char *problem;
	bool amiss = false;
	uint8_t held = 0;

	bus(true, false);
	if (!leaving && peek((uint8_t)(RECORD_AT + 4 + where), &held, 1) == NULL && held != written[where]) {
		amiss = true;              /* (said once the bus is let go) */
	}
	problem = put((uint8_t)(4 + where), (uint8_t)step);
	if (problem == NULL) {
		written[where] = (uint8_t)step;
	}
	if (where == 0 && step >= 0x10) {
		(void)put((uint8_t)(step >= 0xd0 ? NOTE_MIC : NOTE_PART), (uint8_t)step);
	}
	bus(false, false);
	if (!leaving) {
		if (amiss) {
			say("black box: the record's byte %u holds %u, not the %u written last\n", 4 + where, held, written[where]);
		}
		if (problem != NULL) {
			say("black box: NOT KEPT: the record's byte %u <- %u: %s\n", 4 + where, step, problem);
		} else {
			say("black box: %s: %u\n", whats[where], step);
		}
	}
}

/* What a panic said: the first COUNT bytes of the kernel's panic buffer, on processor CPU */
void
hakios_blackbox_panic(const char *text, unsigned count, unsigned cpu)
{
	if (!kept) {
		return;
	}
	if (count > TEXT_BYTES) {
		count = TEXT_BYTES;
	}
	bus(true, false);
	(void)put(8, 1);
	(void)put(9, (uint8_t)cpu);
	for (unsigned i = 0; i <= count && i < TEXT_BYTES; i++) {
		char c = i < count ? text[i] : '\0';

		(void)put((uint8_t)(TEXT_AT + i), (uint8_t)(c == '\0' ? 0 : letter((uint8_t)c)));
		if (c == '\0') {
			break;
		}
	}
	bus(false, false);
}
