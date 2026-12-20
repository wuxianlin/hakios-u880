/*
 * A vibration motor on an LDO of one of the PMICs: Qualcomm's "vibrator-LDO" -- the stock driver leds-qpnp-vibrator-ldo.c
 * of Qualcomm's kernels ("qcom,qpnp-vibrator-ldo"; under Android /sys/class/leds/vibrator, with activate, duration and
 * vmax_mv). The motor is the load of one of the PMIC's LDOs: the LDO's voltage is two registers (VSET_LB: millivolts),
 * its output one bit of another (EN_CTL), and that is all the hardware has -- no waveform memory and no gain to
 * speak of, as the Awinic chip of board/haptic.c has. Android plays everything at one voltage, or nothing.
 *
 * Which PMIC and where its registers are is the board's (vibrator { }, board/board.h); the registers and their
 * ways are the stock driver's source, and what Android's device tree of the Alldocube U880 says of its node
 * (qcom,pm7550ba@7/qcom,vibrator@df00: reg <0xdf00>, qcom,vib-ldo-volt-uv <3000000>, qcom,disable-overdrive; read
 * from the tablet on 2026-12-09):
 *
 *   the voltage   VSET_LB, two bytes little-endian: the millivolts, rounded up to the driver's step of 8 (3000 is
 *                 written 3008); the driver's range 1504 to 3544 mV
 *   on, off       EN_CTL's bit 7, a masked write (the stock driver's regmap_update_bits); once on, STATUS1's bit 7
 *                 (VREG_READY) is waited for, every 100 us up to 1 ms, and not coming it is put off again
 *   a play        the voltage, the bit, the wait; Android's shortest play 50 ms, its longest 15 s. Where the
 *                 device tree does not say qcom,disable-overdrive, a play begins at twice the voltage (at most
 *                 3544 mV) for 30 ms and goes on at its own (the board's vibrator { } says overdrive)
 *
 * What Darwin plays is as on that chip (board/haptic.c, which says what the system's feedbacks are and how they
 * come): what Darwin plays on its "Actuator" audio device reaches /dev/hakios-haptic as samples of one channel,
 * written by the audio server's I/O thread (components/audio/audio_plugin.c) -- never waited for there -- and a
 * thread of ours moves the motor by it: a waveform that begins after a pause starts it, a pause ends it, but no
 * play shorter than haptic_tap_ms (the stock's shortest: a shorter one does not move this motor) and none longer
 * than HAPTIC_MAX_MS, after which the motor rests for as long.
 *
 * Nothing here is done unless a boot-arg asks for it:
 *
 *   haptic=1  a look, reading only: the channel, the registers as Android left them. Nothing is written.
 *   haptic=2  ... and one play: the motor on at Android's voltage for haptic_ms (300) milliseconds, the registers
 *              said while it is on and after.
 *   haptic=3  ... and the motor for Darwin until the run ends.
 *   haptic_mv=N  a lower voltage for every play, in millivolts (1504 to the board's: more, or less, is the board's).
 *   haptic_ms=N  haptic=2's play, in milliseconds (1 to 1000).
 *   haptic_tap_ms=N  with 3: the shortest play, in milliseconds (the stock's 50; 1 to 1000).
 *
 * Writing to a PMIC is not like writing anywhere else: the PMICs make the tablet's supplies. So only three
 * registers are ever written (the voltage's two and the enable), each through the LDO's own channel and read
 * back; the channel is looked at again in the arbiter's table before each write. Any surprise -- a write that
 * does not read back, a read that fails, an output that is not confirmed ready -- ends all writing for the run,
 * all but the motor's going off, which never waits on what else went wrong. At the run's end (and on a panic's
 * way out) the motor is off.
 */
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/board/audio.h>
#include <sys/board/input.h>

#include "kernel.h"
#include "board.h"
#include "log.h"

extern void HakiosHapticsReady(void);             /* iokit/Kernel/BoardHaptics.cpp */
extern void HakiosHapticsGone(void);
extern kern_return_t thread_terminate(thread_t thread);

static uint32_t level;
static bool broken, leaving, on;
/*
 * The thread is between registers: set before it looks at `leaving' and writes, cleared after. The run's end sets
 * `leaving' and then waits for this to clear, so that it never meets the motor half switched (written on, `on' not
 * yet set) and the thread starts no writes after it (board/torch.c's rule).
 */
static bool writing;

HAKIOS_DEFINE_SAY(!leaving && ml_get_interrupts_enabled())

#include "mmio.h"
#include "time.h"

#define wait_ms(ms)             hakios_wait_ms((ms), leaving)   /* (spun on the way out) */

/* ---- the PMIC arbiter (versions 5 to 8: board/spmi.h) -------------------------------------------- */
#include "spmi.h"

struct peripheral {
	const char *    name;
	uint16_t        id;             /* slave << 8 | peripheral */
	uint16_t        channel;
	bool            found, writable;
	vm_offset_t     write;          /* its write channel, mapped */
};
static struct peripheral ldo = { .name = "the PMIC's vibrator-LDO" };
static struct hakios_spmi arb;

/* (the arbiter one transfer at a time with the buttons' driver; at the run's end the others are stopped, perhaps holding it) */
static void
lock(void)
{
	if (!leaving) {
		hakios_spmi_lock();
	}
}

static void
unlock(void)
{
	if (!leaving) {
		hakios_spmi_unlock();
	}
}

/* A read's: the bus is not read while the controller of bluetooth { } is on its ROM (spmi.h, hakios_spmi_lock_quiet()) */
static void
lock_quiet(void)
{
	if (!leaving) {
		hakios_spmi_lock_quiet();
	}
}

static const char *spmi_read_once(const struct peripheral *p, uint8_t reg, uint8_t *bytes, uint32_t count);

/*
 * `count' (1 to 8) registers from `reg' on; NULL, or what went wrong. A transfer the arbiter drops now and then
 * (board/torch.c sees one in a thousand or so) is asked for again, twice at most.
 */
static const char *
spmi_read(const struct peripheral *p, uint8_t reg, uint8_t *bytes, uint32_t count)
{
	const char *problem = NULL;

	for (int tries = 0; tries < 3; tries++) {
		if ((problem = spmi_read_once(p, reg, bytes, count)) == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	return problem;
}

static const char *
spmi_read_once(const struct peripheral *p, uint8_t reg, uint8_t *bytes, uint32_t count)
{
	const char *problem;

	if (!p->found) {
		return "no channel";
	}
	lock_quiet();
	problem = hakios_spmi_read(hakios_spmi_observer(&arb, p->channel), reg, bytes, count);
	unlock();
	return problem;
}

/* ---- the vibrator-LDO ------------------------------------------------------------------------------ */

#define VIB_REVISION1           0x00
#define VIB_TYPE                0x04
#define VIB_SUBTYPE             0x05
#define VIB_STATUS1             0x08            /* [7] VREG_READY: the output is up */
#define VIB_READY               0x80
#define VIB_VSET_LB             0x40            /* the voltage: two bytes, millivolts, the low first */
#define VIB_VSET_HB             0x41
#define VIB_EN_CTL              0x46            /* [7] the output on */
#define VIB_EN                  0x80

#define VIB_MV_MIN              1504            /* the stock driver's QPNP_VIB_LDO_VMIN_UV, in mV */
#define VIB_MV_MAX              3544            /* ... and QPNP_VIB_LDO_VMAX_UV */
#define VIB_MV_STEP             8               /* ... and QPNP_VIB_LDO_VOLT_STEP_UV: the voltage is rounded up to it */
#define VIB_READY_US            100             /* the stock polls VREG_READY every 100 us ... */
#define VIB_READY_MOST_US       1000            /* ... for this long at most */
#define ANDROID_TAP_MS          50              /* its shortest play, QPNP_VIB_MIN_PLAY_MS */
#define OVERDRIVE_MS            30              /* its overdrive, QPNP_VIB_OVERDRIVE_PLAY_MS */

#define HAPTIC_MAX_MS           1000            /* no play longer, whatever Darwin does; then as long a rest */
#define SILENT_BELOW            256             /* of 32768: samples no larger are silence */
#define ACTIVE_US               30000           /* a write that was not silence counts for this long */
#define TOLD_EVENTS             24              /* the first so many plays are each said */

static const uint8_t writable_regs[] = { VIB_VSET_LB, VIB_VSET_HB, VIB_EN_CTL };

static uint16_t play_mv;                         /* every play's voltage: Android's (the board's), or haptic_mv= lower */
static uint16_t overdrive_mv;                    /* where the board's Android driver overdrives: what it begins a play at */
static uint8_t en_ctl;                           /* EN_CTL as last read */
static uint32_t tap_ms = ANDROID_TAP_MS;         /* haptic_tap_ms= */
static unsigned plays, cut;                      /* what has been played, for the run's end */

/* whether this board's Android driver begins each play at the overdrive voltage (vibrator { } overdrive) */
static bool
overdrive(void)
{
	return hakios_board()->vibrator.overdrive;
}

static void
give_up(const char *why)
{
	if (!broken) {
		broken = true;
		say("haptic: %s: no more writing to the LDO for the rest of the run\n", why);
	}
}

/* One byte to the LDO, made (a dropped write has not been: asked for again); NULL, or what went wrong. */
static const char *
send(uint8_t reg, uint8_t value)
{
	const char *problem = NULL;

	for (int tries = 0; tries < 3; tries++) {
		lock();
		problem = hakios_spmi_write(ldo.write, reg, value);
		unlock();
		if (problem == NULL || strcmp(problem, SPMI_SAYS_DROPPED) != 0) {
			break;
		}
	}
	return problem;
}

static bool
get(uint8_t reg, uint8_t *value)
{
	const char *problem = spmi_read(&ldo, reg, value, 1);

	if (problem != NULL) {
		say("haptic: reading 0x%02x: %s\n", reg, problem);
		return false;
	}
	return true;
}

/*
 * One of the three registers written and read back: false, and no more writing, if it cannot be or does not read
 * back. The channel is looked at again in the arbiter's table first (it is still the LDO's).
 */
static bool
put(uint8_t reg, uint8_t value)
{
	const char *problem;
	uint8_t back = 0xff;
	bool allowed = false;

	for (size_t i = 0; i < sizeof(writable_regs); i++) {
		allowed |= writable_regs[i] == reg;
	}
	if (broken || !allowed || !ldo.writable || ldo.write == 0 || ldo.id == 0) {
		give_up(allowed ? "a write that may not be made" : "a register that is not to be written");
		return false;
	}
	if (SPMI_ID_OF(hakios_spmi_channel_map(&arb, ldo.channel)) != ldo.id) {
		give_up("the arbiter's channel is no longer the LDO's");
		return false;
	}
	if ((problem = send(reg, value)) != NULL || (problem = spmi_read(&ldo, reg, &back, 1)) != NULL) {
		say("haptic: 0x%02x <- 0x%02x: %s\n", reg, value, problem);
		give_up("a write that failed");
		return false;
	}
	if (back != value) {
		say("haptic: 0x%02x <- 0x%02x, but it reads 0x%02x\n", reg, value, back);
		give_up("a register that did not read back as written");
		return false;
	}
	if (reg == VIB_EN_CTL) {
		en_ctl = value;
	}
	return true;
}

/*
 * The output switched: EN_CTL's bit 7, the other bits as they are (the stock's masked write). Off is not refused
 * once writing has been given up on, and where its read fails it goes on from the value last read, so that off
 * never waits on what else went wrong.
 */
static bool
switch_output(bool enable)
{
	uint8_t now = en_ctl;
	bool read = get(VIB_EN_CTL, &now);

	if (read) {
		en_ctl = now;
	} else {
		now = en_ctl;
	}
	if (enable) {
		if (!read) {
			give_up("a read that failed");
			return false;
		}
		return (now & VIB_EN) != 0 || put(VIB_EN_CTL, (uint8_t)(now | VIB_EN));
	}
	if (!ldo.writable || ldo.write == 0 || ldo.id == 0) {
		return false;
	}
	if (SPMI_ID_OF(hakios_spmi_channel_map(&arb, ldo.channel)) != ldo.id) {
		return false;
	}
	if (send(VIB_EN_CTL, (uint8_t)(now & ~VIB_EN)) != NULL) {
		return false;
	}
	en_ctl = (uint8_t)(now & ~VIB_EN);
	return true;
}

/* The stock's poll: VREG_READY within a millisecond, looked at every 100 us. */
static bool
ready(void)
{
	uint8_t status = 0;

	for (uint32_t us = 0;; us += VIB_READY_US) {
		if (!get(VIB_STATUS1, &status)) {
			return false;
		}
		if ((status & VIB_READY) != 0) {
			return true;
		}
		if (us >= VIB_READY_MOST_US) {
			say("haptic: the output is not confirmed ready after %u us (status 0x%02x)\n", us, status);
			return false;
		}
		delay_for_interval(VIB_READY_US, NSEC_PER_USEC);
	}
}

/* The voltage, as the stock driver writes it: the millivolts rounded up to its step of 8. */
static uint16_t
code_of(uint16_t mv)
{
	return (uint16_t)(((uint32_t)mv * 1000 + 8000 - 1) / 8000 * VIB_MV_STEP);
}

static bool
set_voltage(uint16_t mv)
{
	uint16_t code = code_of(mv);

	return put(VIB_VSET_LB, (uint8_t)(code & 0xff)) && put(VIB_VSET_HB, (uint8_t)(code >> 8));
}

/* The output on at `mv' (the voltage first, as the stock driver has it), and confirmed ready. */
static bool
start(uint16_t mv)
{
	bool ok = false;

	__atomic_store_n(&writing, true, __ATOMIC_SEQ_CST);
	if (!leaving && !broken) {
		ok = set_voltage(mv) && switch_output(true) && ready();
		if (!ok && !broken) {
			/* the stock's own way out of an output that is not ready: the LDO kept off */
			(void)switch_output(false);
			give_up("the output did not come up");
		}
	}
	on = ok;
	__atomic_store_n(&writing, false, __ATOMIC_SEQ_CST);
	return ok;
}

/* The motor off; false if the bit could not be written (it is not read back: what is off is not waited for). */
static bool
stop(void)
{
	bool ok;

	__atomic_store_n(&writing, true, __ATOMIC_SEQ_CST);
	ok = switch_output(false);
	on = false;
	__atomic_store_n(&writing, false, __ATOMIC_SEQ_CST);
	return ok;
}

static void
find_channel(struct peripheral *p)
{
	for (uint32_t n = 0; n < arb.channels; n++) {
		uint32_t map = hakios_spmi_channel_map(&arb, n), owner;

		if (map == 0 || SPMI_ID_OF(map) != p->id) {
			continue;
		}
		owner = hakios_spmi_channel_owner(&arb, n);
		say("haptic: channel %u is %s (%#x); written by system %u%s\n", n, p->name, map, owner,
		    owner == arb.system ? ", which is us" : "");
		if (!p->found || owner == arb.system) {
			p->found = true;
			p->channel = (uint16_t)n;
			p->writable = owner == arb.system;
		}
	}
	if (!p->found) {
		say("haptic: no channel of the arbiter is %s\n", p->name);
	}
}

/* The registers of the peripheral, 0x00 to 0x4f, as they are. */
static void
show_registers(void)
{
	uint8_t r[8];
	char line[200];

	for (unsigned base = 0; base < 0x50; base += 0x10) {
		int n = snprintf(line, sizeof(line), "haptic: 0x%02x:", base);

		for (unsigned i = 0; i < 0x10; i += 8) {
			if (spmi_read(&ldo, (uint8_t)(base + i), r, 8) != NULL) {
				n += snprintf(line + n, sizeof(line) - (size_t)n, " (unreadable)");
				continue;
			}
			for (unsigned j = 0; j < 8; j++) {
				n += snprintf(line + n, sizeof(line) - (size_t)n, " %02x", r[j]);
			}
		}
		say("%s\n", line);
	}
}

/* The registers of the peripheral again, a byte at a time (run 343: eight at a time is the torch's way; here the two are compared). */
static void
show_registers_bytewise(void)
{
	char line[200];
	int n;

	for (unsigned base = 0x30; base < 0x50; base += 0x10) {
		n = snprintf(line, sizeof(line), "haptic: 0x%02x, a byte at a time:", base);
		for (unsigned i = 0; i < 0x10; i++) {
			uint8_t v = 0;

			n += snprintf(line + n, sizeof(line) - (size_t)n, get((uint8_t)(base + i), &v) ? " %02x" : " ??", v);
		}
		say("%s\n", line);
	}
}

/* What the four registers say, at a moment of a play. */
static void
show_state(const char *when)
{
	uint8_t status = 0, en = 0, low = 0, high = 0;

	if (get(VIB_STATUS1, &status) && get(VIB_EN_CTL, &en) && get(VIB_VSET_LB, &low) && get(VIB_VSET_HB, &high)) {
		say("haptic: %s: status 0x%02x (%s), the voltage %u mV, enable 0x%02x (%s)\n", when, status,
		    (status & VIB_READY) != 0 ? "the output is up" : "the output is NOT up", (high << 8) | low, en,
		    (en & VIB_EN) != 0 ? "on" : "off");
	}
}

/* ---- what Darwin plays ------------------------------------------------------------------------------ */

static volatile uint64_t heard_us;              /* when the last write that was not silence came */
static volatile uint64_t quiet_us;              /* when the last write that was silence came */
static volatile uint64_t onset_us;              /* when Darwin's last waveform began: the first write not silence after a pause */
static volatile uint32_t heard_peak;            /* the largest sample of that waveform */
static uint64_t written_frames;

/* From the audio server's I/O thread: never waits. */
static int
haptic_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int16_t samples[256];
	int error = 0;

	while (uio_resid(uio) >= 2) {
		user_ssize_t bytes = uio_resid(uio);
		uint32_t peak = 0;

		if (bytes > (user_ssize_t)sizeof(samples)) {
			bytes = sizeof(samples);
		}
		bytes &= ~(user_ssize_t)1;
		if ((error = uiomove((caddr_t)samples, (int)bytes, uio)) != 0) {
			break;
		}
		for (unsigned i = 0; i < bytes / 2; i++) {
			uint32_t v = samples[i] < 0 ? (uint32_t)-(int32_t)samples[i] : (uint32_t)samples[i];

			peak = v > peak ? v : peak;
		}
		written_frames += (uint64_t)bytes / 2;
		if (peak > SILENT_BELOW) {
			uint64_t now = now_us();

			/* (a waveform begins after a pause: nothing heard for ACTIVE_US, or silence written since the last of one) */
			if (heard_us == 0 || quiet_us > heard_us || now - heard_us >= ACTIVE_US) {
				onset_us = now;
				heard_peak = 0;
				thread_wakeup((event_t)&onset_us);      /* the thread at once, rather than at its next look */
			}
			heard_us = now;
			if (peak > heard_peak) {
				heard_peak = peak;
			}
		} else {
			quiet_us = now_us();
		}
	}
	return error;
}

static int
haptic_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}

static const struct cdevsw haptic_cdevsw = {
	.d_open = haptic_open, .d_close = haptic_open, .d_read = eno_rdwrt, .d_write = haptic_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

static void
serve(void)
{
	enum { IDLE, ON, REST } state = IDLE;
	uint64_t since = 0, rest_until = 0, played = 0, onset = 0;
	int major = cdevsw_add(-1, &haptic_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-haptic") == NULL) {
		say("haptic: /dev/hakios-haptic cannot be made\n");
		return;
	}
	say("haptic: THE MOTOR PLAYS WHAT DARWIN PLAYS ON ITS ACTUATOR (/dev/hakios-haptic) from here on, until the run ends: "
	    "at %u mV, %u ms at the shortest, %u ms at the longest\n", play_mv, tap_ms, HAPTIC_MAX_MS);
	HakiosHapticsReady();           /* the service Darwin's haptic server waits for (iokit/Kernel/BoardHaptics.cpp) */
	while (!broken && !leaving) {
		uint64_t now = now_us();
		bool active = heard_us != 0 && now - heard_us < ACTIVE_US;

		switch (state) {
		case IDLE:
			/* a waveform of Darwin's that has begun since the last play ended */
			if (active && onset_us != onset) {
				if (start(play_mv)) {
					state = ON;
					since = now;
					onset = onset_us;
					plays++;
					if (plays <= TOLD_EVENTS) {
						say("haptic: play %u: Darwin's waveform (its peak %u of 32768 so far) started the motor %llu us "
						    "after its first write\n", plays, heard_peak, now - onset_us);
					}
				}
			}
			break;
		case ON:
			if (now - since > HAPTIC_MAX_MS * 1000ull) {
				cut++;
				played = now - since;
				rest_until = now + HAPTIC_MAX_MS * 1000ull;
				if (stop()) {
					state = REST;
					if (plays <= TOLD_EVENTS) {
						say("haptic: play %u: CUT at the limit after %llu ms; the motor rests for %u ms\n", plays, played / 1000,
						    HAPTIC_MAX_MS);
					}
				}
			} else if (!active && now - since >= tap_ms * 1000ull) {
				played = now - since;
				if (stop()) {
					state = IDLE;
					if (plays <= TOLD_EVENTS) {
						say("haptic: play %u: Darwin stopped, and so does the motor after %llu ms\n", plays, played / 1000);
					}
				}
			}
			break;
		case REST:
			if (now >= rest_until) {
				state = IDLE;
			}
			break;
		}
		/* a look every 4 ms, or at once when haptic_write() has a waveform's beginning */
		if (leaving) {
			wait_ms(4);
		} else {
			assert_wait_timeout((event_t)&onset_us, THREAD_UNINT, 4000, NSEC_PER_USEC);
			thread_block(THREAD_CONTINUE_NULL);
		}
	}
	if (on) {
		(void)stop();               /* (given up on with the motor on: it is not left so) */
	}
	say("haptic: the motor is given up on (%u plays, %u cut at %u ms), from %llu frames Darwin wrote\n", plays, cut, HAPTIC_MAX_MS,
	    written_frames);
	/* the service taken away: audiomxd is not to go on being told that the firmware is ready (not on the way out,
	 * where nothing is asked of IOKit: the motor was put out by the run's end, not by a fault) */
	if (!leaving) {
		HakiosHapticsGone();
	}
}

/* haptic=2: one play, as a notification's: as the stock driver makes it. */
static void
one_play(uint32_t ms)
{
	uint64_t until, began;

	say("haptic: the motor ON at %u mV for %u ms%s\n", play_mv, ms, overdrive() ? " (Android's overdrive first)" : "");
	if (!start(overdrive() ? overdrive_mv : play_mv)) {
		return;
	}
	plays++;
	began = now_us();
	wait_ms(OVERDRIVE_MS / 2);
	show_state("15 ms into the play");
	show_registers_bytewise();
	if (overdrive()) {
		/* (the stock's overdrive timer: 30 ms after the play began, the voltage it goes on at) */
		for (until = began + OVERDRIVE_MS * 1000ull; now_us() < until;) {
			wait_ms(1);
		}
		if (!set_voltage(play_mv) || !ready()) {
			(void)stop();
			give_up("the voltage after the overdrive was not confirmed");
			return;
		}
		show_state("after the overdrive");
	}
	for (until = began + ms * 1000ull; now_us() < until && !leaving;) {
		wait_ms(10);
	}
	show_state("at the end of the play");
	say("haptic: off after %llu ms: %s\n", (now_us() - began) / 1000, stop() ? "written" : "OFF NOT WRITTEN");
	show_state("after it");
}

/* ---- the start ------------------------------------------------------------------------------------- */

static void
haptic_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint8_t id[2] = { 0, 0 }, revision = 0, status = 0, low = 0, high = 0;
	uint16_t android_mv = hakios_board()->vibrator.mv;
	uint32_t ms = 300;

	say("haptic: level %u: %s\n", level, level == 1 ? "a look, reading only" : level == 2 ? "one play" : "the motor for Darwin");
	if (!hakios_spmi_map(&arb)) {
		say("haptic: PMIC arbiter version %#x, not 5, 7 or 8: nothing done\n", arb.version);
		goto out;
	}
	find_channel(&ldo);
	if (!ldo.found || spmi_read(&ldo, VIB_TYPE, id, 2) != NULL || spmi_read(&ldo, VIB_REVISION1, &revision, 1) != NULL) {
		say("haptic: the LDO cannot be read\n");
		goto out;
	}
	say("haptic: the LDO says type %#x, subtype %#x, revision %#x\n", id[0], id[1], revision);
	if (get(VIB_STATUS1, &status) && get(VIB_VSET_LB, &low) && get(VIB_VSET_HB, &high) && get(VIB_EN_CTL, &en_ctl)) {
		say("haptic: as Android left them: status 0x%02x, the voltage %u mV (Android's %u, which its driver writes %u), "
		    "enable 0x%02x (%s)\n", status, (high << 8) | low, android_mv, code_of(android_mv), en_ctl,
		    (en_ctl & VIB_EN) != 0 ? "on" : "off");
	}
	show_registers();
	show_registers_bytewise();
	if (level < 2) {
		goto out;
	}
	if (!ldo.writable) {
		say("haptic: the channel is not ours to write through: nothing written\n");
		goto out;
	}
	ldo.write = hakios_spmi_map_write(&arb, ldo.channel);
	play_mv = android_mv;
	if (PE_parse_boot_argn("haptic_mv", &play_mv, sizeof(play_mv)) && (play_mv < VIB_MV_MIN || play_mv > android_mv)) {
		say("haptic: haptic_mv=%u is outside %u to the board's %u mV: Android's\n", play_mv, VIB_MV_MIN, android_mv);
		play_mv = android_mv;
	}
	overdrive_mv = (uint16_t)(android_mv * 2 > VIB_MV_MAX ? VIB_MV_MAX : android_mv * 2);
	if (PE_parse_boot_argn("haptic_tap_ms", &tap_ms, sizeof(tap_ms)) && (tap_ms < 1 || tap_ms > HAPTIC_MAX_MS)) {
		say("haptic: haptic_tap_ms=%u is outside 1 to %u: the stock's %u\n", tap_ms, HAPTIC_MAX_MS, ANDROID_TAP_MS);
		tap_ms = ANDROID_TAP_MS;
	}
	if (PE_parse_boot_argn("haptic_ms", &ms, sizeof(ms)) && (ms < 1 || ms > HAPTIC_MAX_MS)) {
		say("haptic: haptic_ms=%u is outside 1 to %u: 300\n", ms, HAPTIC_MAX_MS);
		ms = 300;
	}
	if (level == 2) {
		one_play(ms);
	} else {
		serve();
	}
out:
	say("haptic: done\n");
	thread_terminate(current_thread());
}

void
hakios_haptic_ldo_init(void)
{
	thread_t thread;

	if (!PE_parse_boot_argn("haptic", &level, sizeof(level)) || level == 0) {
		return;
	}
	if (!hakios_board_has(HAKIOS_HAS_HAPTIC_PMIC_LDO)) {
		/* the registers below are one family of PMICs': not on a board that does not say it has this LDO */
		say("haptic: disabled: this board's board.dts lists no \"haptic-pmic-ldo\"\n");
		level = 0;
		return;
	}
	if (hakios_board()->spmi.core == 0) {
		say("haptic: disabled: the SoC file's spmi { } does not say where the arbiter is\n");
		level = 0;
		return;
	}
	if (hakios_board()->vibrator.ldo == 0 || hakios_board()->vibrator.mv == 0) {
		say("haptic: disabled: the board file does not say where the LDO is (vibrator { })\n");
		level = 0;
		return;
	}
	ldo.id = hakios_board()->vibrator.ldo;
	level = level > 3 ? 3 : level;
	if (kernel_thread_start(haptic_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

/* At the run's end and on a panic's way out: the motor off, if it was ever on. */
void
hakios_haptic_ldo_quiesce(void)
{
	uint8_t en = 0xff, low = 0, high = 0;

	if (level < 2 || ldo.write == 0) {
		return;
	}
	__atomic_store_n(&leaving, true, __ATOMIC_SEQ_CST);
	for (unsigned i = 0; i < 100 && __atomic_load_n(&writing, __ATOMIC_SEQ_CST); i++) {
		wait_ms(1);             /* (the thread finishing what it writes: 100 ms at most) */
	}
	if (on) {
		say("haptic: at the run's end: the motor %s\n", stop() ? "stopped" : "COULD NOT BE STOPPED");
	}
	(void)spmi_read(&ldo, VIB_EN_CTL, &en, 1);
	(void)spmi_read(&ldo, VIB_VSET_LB, &low, 1);
	(void)spmi_read(&ldo, VIB_VSET_HB, &high, 1);
	say("haptic: at the run's end the LDO reads: enable 0x%02x, the voltage %u mV%s (%u plays, %u cut at %u ms)\n", en,
	    (high << 8) | low, (en & VIB_EN) == 0 ? ", off" : ", NOT OFF", plays, cut, HAPTIC_MAX_MS);
}
