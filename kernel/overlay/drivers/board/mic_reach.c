/*
 * The microphones behind the low-power audio subsystem, recorded through a DSP that speaks AudioReach -- the OnePlus
 * 13's does.  Nothing here happens unless boot-arg mic=N asks for it, with adsp=1 (board/adsp.c), which calls
 * hakios_mic_reach_dsp_up() once the DSP's audio services are up; the board lists the feature "mic-wcd939x" and says
 * how its microphones are wired (mic { }: which DMIC each is, the decimator, the codec DMA interface; lpass { }: where
 * the macros are; mic { } prm-cores, prm-clocks: what is asked of the DSP's resource manager first).
 *
 * How the stock software of that phone records (its mixer paths, and the vendor's bolero, swr-mstr-ctrl and pinctrl-lpi):
 * the bottom microphone is its DMIC2 and the back one its DMIC0, each into decimator 2 of the TX macro ("TX DMIC MUX2")
 * and out through the codec DMA interface TX_CDC_DMA_TX_3 -- the LPAIF RXTX block's interface 4.  The K90, the other
 * SM8750 phone, has its microphones the same way (DMIC0 into decimator 1, the same interface), and what is sent to the
 * DSP is its driver's (annibale_mic.c), as it was heard there:
 *   - the resource manager (GPR port 2) asked for the hardware cores LPASS and DCODEC (PARAM_ID_RSC_HW_CORE) and the
 *     clocks VA_MCLK, VA_2X_MCLK and TX_MCLK (PARAM_ID_RSC_AUDIO_HW_CLK): without them the macros' registers are not
 *     touched at all (an access to a block without its clock may hang the bus);
 *   - the VA macro's frame generator, the DMIC's clock, the TX macro's frame generator and its decimator: the DMIC
 *     selected, 48 kHz, unmuted, 0 dB;
 *   - two graphs over GPR (GPR port 1): SG_MIC (0x4007) holds the codec DMA source (MOD_CODEC_DMA_SOURCE, IID 0x6071:
 *     the LPAIF block, the interface, the decimator's channel); SG_CAPTURE (0x4003) the multi-format converter, the PCM
 *     converter, the PCM encoder and the shared-memory reader (MOD_RD_SHMEM, IID 0x6021), linked source -> MFC ->
 *     converter -> encoder -> reader.  Prepared both, the capture one started first;
 *   - four reads of 20 ms (960 frames) in flight: each a command to the reader's own port with the address of a slot of
 *     the memory the DSP is given (board/sound.c's, mapped by a command of its own), its "done" an event nobody waits
 *     for.  What comes back is harvested into a ring.
 *
 *   mic=1    a look: the resource manager's votes asked for, then -- only if all were given -- the registers of the VA
 *            and the TX macros, of the DMIC clocks and of the decimator read, nothing written to any of them
 *   mic=2    ... and the microphones listened to for mic_secs seconds (default 10, at most 600) the way the stock
 *            software records from them; each second's level goes to the log; with rec_sound=N rec_sound_mic=1 the
 *            samples go into the recording that ./bench sound fetches.  Then all of it undone, in reverse
 *   mic_sweep=1    with mic=2: one combination after another tried, each listened to for mic_sweep_secs seconds (default 2)
 *            -- which DMIC, which decimator, the clock's divider and the frame counters' way --, and said of each: so one
 *            round tells a dead input (a constant stream, or the fill's pattern still there: the DSP wrote nothing) from
 *            a microphone's
 *   mic=3    ... and first the codec's (a WCD9395): brought up by hand over SoundWire and its MIC BIAS1 put on, which the
 *            stock software feeds the DMICs from -- with the codec in reset none of them says anything
 *   mic=4    the main microphone for Darwin (/dev/hakios-mic), up while Darwin records, as board/mic.c has it
 *
 * What is asked for is given back at the end, and before the DSP is shut down (hakios_mic_reach_dsp_down()).  The
 * resource manager's votes are not taken back: none of these drivers has a command for it, and the DSP is shut down.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <libkern/OSAtomic.h>
#include <mach/mach_types.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/board/audio.h>
#include <sys/conf.h>
#include <sys/systm.h>
#include <sys/uio.h>

#include "kernel.h"
#include "board.h"
#include "log.h"
#include "mmio.h"
#include "time.h"
#include "cmd_db.h"                 /* the command database the boot loader leaves: RPMh's resources by name */
#include "rpmh.h"                   /* hakios_rpmh_send_rsc(): a request to RPMh through the sequencer */

extern void hakios_rpmh_lock(void);          /* the slot set is one for all its users (sys/board/input.h) */
extern void hakios_rpmh_unlock(void);

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

/* the audio DSP's AudioReach services, over GPR (hakios_adsp_gpr_to(), board/adsp.c) */
extern bool hakios_adsp_gpr_to(uint32_t source_port, uint32_t dest_port, uint32_t token, uint32_t opcode, const void *payload,
    uint32_t length, uint32_t ms, struct hakios_apr_answer *answer);
extern bool hakios_adsp_audio_reach(void);

void hakios_mic_reach_dsp_up(void);
void hakios_mic_reach_dsp_down(void);

static LCK_GRP_DECLARE(mic_lock_group, "hakios-mic-reach");
static LCK_MTX_DECLARE(mic_lock, &mic_lock_group);      /* what is asked for, and given back */

#define say(...)       hakios_say("mic: " __VA_ARGS__)

/* K90's numbers of AudioReach: the ports, the commands, the modules */
#define GPR_PORT_APM                  1u
#define GPR_PORT_PRM                  2u
#define GPR_BASIC_RSP_RESULT          0x02001005u
#define MIC_SRC_PORT                  0x2002u
#define OP_MEM_MAP                    0x0100100cu
#define OP_MEM_MAP_DONE               0x02001001u
#define OP_GRAPH_OPEN                 0x01001000u
#define OP_SET_CFG                    0x01001006u
#define OP_GRAPH_PREPARE              0x01001001u
#define OP_GRAPH_START                0x01001002u
#define OP_GRAPH_STOP                 0x01001003u
#define OP_GRAPH_CLOSE                0x01001004u
#define OP_PRM_REQUEST                0x0100100fu
#define OP_PRM_REQUESTED              0x02001002u
#define OP_READ_BUF                   0x0400100bu
#define OP_READ_BUF_DONE              0x05001005u
#define PARAM_RSC_AUDIO_HW_CLK        0x0800102cu
#define PARAM_RSC_HW_CORE             0x08001032u
#define PARAM_RSC_CPU_LPR           0x08001a6eu
#define OP_PRM_RELEASE              0x01001010u
#define OP_PRM_RELEASED             0x02001003u
#define PARAM_CODEC_DMA_INTF_CFG      0x08001063u
#define PARAM_HW_EP_FRAME_SIZE_FACTOR 0x08001018u
#define PARAM_HW_EP_MF                0x08001017u
#define PARAM_HW_EP_POWER_MODE_CFG    0x08001176u
#define PARAM_MFC_OUTPUT_MEDIA_FORMAT 0x08001024u
#define PARAM_PCM_OUTPUT_FORMAT_CFG   0x08001008u
#define MOD_RD_SHMEM                  0x07001001u
#define MOD_PCM_CNV                   0x07001003u
#define MOD_PCM_ENC                   0x07001004u
#define MOD_MFC                       0x07001015u
#define MOD_CODEC_DMA_SOURCE          0x07001024u
#define SG_CAPTURE                    0x4003u
#define SG_MIC                        0x4007u
#define IID_CAP_SHMEM                 0x6021u
#define IID_CAP_ENC                   0x6022u
#define IID_CAP_CNV                   0x6023u
#define IID_CAP_MFC                   0x6025u
#define IID_MIC_SOURCE                0x6071u
#define MIC_WAIT_MS                   8000            /* the graph's asks wait as long as K90's do */

#define MIC_PRM_MOST                 4               /* the most cores, and clocks, the board may name */
#define MIC_RATE                     48000
#define MIC_PERIOD_FRAMES            960             /* 20 ms */
#define MIC_PERIOD_BYTES             (MIC_PERIOD_FRAMES * 2)
#define MIC_PERIODS                  4               /* in flight at once */
#define READ_TOKEN                   0x40000000u
#define MIC_PATTERN                  ((int16_t)0x5a5a)   /* what no microphone says: a sample still of it was not written */

/* the macros' registers (bolero: the VA macro's and the TX macro's own sheets) */
struct block { const char *name; vm_offset_t base; };
static struct block va = { "the VA macro" }, tx = { "the TX macro" };
#define VA_MCLK_CONTROL               0x0000          /* bit 0: the core clock on */
#define VA_FS_CNT_CONTROL             0x0004          /* the frame counter: bit 6 bypass, bits 1:0 clear and enable */
#define VA_SWR_CONTROL               0x0008          /* the SoundWire master's clock and its reset */
#define VA_CORE_ID_0                  0x00c0          /* four words: which bolero it is */
#define VA_FS_BROADCAST               0x0080          /* bit 1: the frame sync to the TX macro */
#define VA_DMIC_CTL(pair)             (0x0084 + 4 * (pair))   /* a DMIC pair's clock: bit 0 the even one's, bits 3:1 the rate */
#define VA_RESET_ALL_DMICS            0x0094          /* bit 7: all the DMICs held in reset */
#define TX_MCLK_CONTROL               0x0000
#define TX_FS_CNT_CONTROL             0x0004
#define TX_SWR_CONTROL               0x0008          /* bit 0: the SoundWire's clock; the decimators hear nothing of the bus without it */
#define TX_SWR_AMIC_CTL(n)           (0x00d0 + 4 * (n))     /* the clocks of its SoundWire microphones, 0 and 1: 0, as Linux's probe leaves them */
#define TX_PATH_SEC7(d)              (0x042c + 0x80 * (d))  /* a path's: the first one's 0x0a, as Linux's probe leaves it */
#define TX_FREQ_MCLK                  0x0090          /* bit 0: the clock of the decimators' path */
#define TX_FS_BROADCAST               0x0080
#define TX_DEC_MUX_CFG0(d)            (0x0100 + 8 * (d))      /* [7:4] 1..8: DMIC0..7; [3:0] the SoundWire input */
#define TX_DEC_MUX_CFG1(d)            (0x0104 + 8 * (d))      /* [1:0] 0: a DMIC, 1: the SoundWire input */
#define TX_PATH_CTL(d)                (0x0400 + 0x80 * (d))   /* [5] clock on, [4] muted, [3:0] 4: 48 kHz */
#define TX_PATH_CFG(d)                (0x0404 + 0x80 * (d))   /* [7] a DMIC, [6:5] the filter's corner: 2 is 150 Hz, 0 is 4 Hz; [4] the reset's 1 */
#define TX_PATH_GAIN(d)               (0x040c + 0x80 * (d))
#define TX_PATH_HPF(d)                (0x0418 + 0x80 * (d))   /* the filter's settling: 0, 1, 2 as its sheet says */

static unsigned mic_regdump;                /* EXPERIMENT, boot-arg mic_regdump=1: the codec's registers said before anything of ours is written to them */
static uint32_t level, mic_secs = 10, mic_sweep, mic_sweep_secs = 2;
static unsigned mic_tenths;                 /* EXPERIMENT: the mic_tenths boot-argument (Darwin's recording said by tenths of a second) */
static bool corner_back;                      /* the filter's corner as the path was set is still to come back (listen(): 300 ms on) */
static uint32_t corner_set, corner_periods;   /* that corner (the register's bits 6 and 5), and the periods read since the path came up */
#define MIC_CORNER_PERIODS        15             /* 300 ms of the path's periods of 20 ms */
static uint32_t mic_dmic, mic_mux, mic_dec, mic_lpaif, mic_intf, mic_div = 5, mic_v41 = 1;
static bool running, stopping, broken;
static bool memory_taken, mic_mapped, clocks_up, dec_up, codec_held;   /* codec_held: up across a sweep's combinations */
static bool codec_up;                      /* codec_on() was made, and codec_off() not yet */
static bool island_voted;                    /* a hardware core was given by the resource manager, any time this run */
static uint64_t mapped_address;
static bool last_was_dead;                    /* of the last listen(): a constant stream, or nothing written */
static bool last_second_whole;                /* of the last listen(): whether a whole second came, to decide of */
static uint32_t graphs_opened, graphs_started;    /* bit 0: SG_MIC, bit 1: SG_CAPTURE */
static uintptr_t mic_memory;
static uint64_t mic_address;
static uint32_t map_handle;

/* ---- a command to one of the services ------------------------------------------------------------------------------ */

/* The packet: a command's wrapper of sixteen bytes, then its parameter blocks.  A block: the module's instance id, the
 * parameter's id, the payload's size and its address (none: it is in the packet); padded to eight. */
static uint8_t rb[1024];
static uint32_t rb_at;

static void
rb_reset(void)
{
	rb_at = 16;
	bzero(rb, 16);
}

static void
rb_put32(uint32_t v)
{
	if (rb_at + 4 <= sizeof(rb)) {
		memcpy(rb + rb_at, &v, 4);
		rb_at += 4;
	}
}

static void
rb_put16(uint16_t v)
{
	if (rb_at + 2 <= sizeof(rb)) {
		memcpy(rb + rb_at, &v, 2);
		rb_at += 2;
	}
}

static void
rb_put8(uint8_t v)
{
	if (rb_at < sizeof(rb)) {
		rb[rb_at++] = v;
	}
}

static uint32_t
rb_param_begin(uint32_t iid, uint32_t id)
{
	uint32_t at = rb_at;

	rb_put32(iid);
	rb_put32(id);
	rb_put32(0);
	rb_put32(0);
	return at;
}

static void
rb_param_end(uint32_t at)
{
	uint32_t pad = (rb_at + 7u) & ~7u;

	while (rb_at < pad && rb_at < sizeof(rb)) {
		rb[rb_at++] = 0;
	}
	memcpy(rb + at + 8, &(uint32_t){ rb_at - at - 16 }, 4);
}

static void
rb_cmd_end(void)
{
	memcpy(rb + 12, &(uint32_t){ rb_at - 16 }, 4);
}

/* The packet as it stands over GPR to `port', its answer waited for up to ms: true when the answer is the basic one with
 * status 0 and nothing else was wanted, or the opcode `wanted' (then in *answer). */
static bool
send(const char *what, uint32_t port, uint32_t opcode, uint32_t wanted, uint32_t ms, struct hakios_apr_answer *answer)
{
	struct hakios_apr_answer local;
	uint32_t status;

	if (answer == NULL) {
		answer = &local;
	}
	if (!hakios_adsp_gpr_to(MIC_SRC_PORT, port, 0, opcode, rb, rb_at, ms, answer)) {
		say("%s: NO ANSWER within %u ms\n", what, ms);
		return false;
	}
	if (answer->opcode == GPR_BASIC_RSP_RESULT) {
		/* the basic answer: of this command, and its status */
		status = answer->words[1];
		if (answer->words[0] != opcode) {
			say("%s: the answer is of another command (opcode %#x)\n", what, answer->words[0]);
			return false;
		}
		if (status != 0) {
			say("%s: REFUSED (%s)\n", what, hakios_apr_status_name(status));
			return false;
		}
		say("%s: done\n", what);
		return wanted == 0;                       /* (a good result is not the answer a command waits for in an opcode of its own) */
	}
	if (wanted != 0 && answer->opcode == wanted) {
		return true;
	}
	say("%s: an answer not expected (opcode %#x, %u bytes: %#x %#x)\n", what, answer->opcode, answer->length,
	    answer->words[0], answer->words[1]);
	return false;
}

/*
 * What the resource manager says of a request of a resource (its prm_rsp_req_rel_hw_rsc): the resource's id, and the
 * status -- 0 when it is given; when it is not, the resource's own saying follows it, not read here.  send() with the
 * manager's answer waited for leaves it in *answer.  (Taken by the opcode of the answer alone, "accepted" was said of what
 * was refused as well: the status is what says, 2026-11-26.)
 */
static bool
prm_taken(const struct hakios_apr_answer *answer, uint32_t resource, const char *what)
{
	if (answer->length < 8) {
		say("%s: the manager's answer is %u bytes: no status in it\n", what, answer->length);
		return false;
	}
	if (answer->words[0] != resource) {
		say("%s: the manager's answer is of another resource (%#x)\n", what, answer->words[0]);
		return false;
	}
	if (answer->words[1] != 0) {
		say("%s: REFUSED (the manager's status %u%s)\n", what, answer->words[1], answer->length > 8 ? ", and more said after it" : "");
		return false;
	}
	return true;
}

/* One command over GPR: the packet's wrapper sized to its parameters, then sent. */
static bool
command(const char *what, uint32_t port, uint32_t opcode, uint32_t wanted, uint32_t ms, struct hakios_apr_answer *answer)
{
	rb_cmd_end();
	return send(what, port, opcode, wanted, ms, answer);
}

/* ---- the resource manager: the cores and the clocks first --------------------------------------------------------- */

static bool
prm_core(uint32_t core)
{
	struct hakios_apr_answer answer;
	char what[48];
	uint32_t at;

	rb_reset();
	at = rb_param_begin(GPR_PORT_PRM, PARAM_RSC_HW_CORE);
	rb_put32(core);
	rb_param_end(at);
	snprintf(what, sizeof(what), "the hardware core %u", core);
	say("the resource manager: %s\n", what);
	if (!command(what, GPR_PORT_PRM, OP_PRM_REQUEST, OP_PRM_REQUESTED, 2000, &answer) ||
	    !prm_taken(&answer, PARAM_RSC_HW_CORE, what)) {
		return false;
	}
	island_voted = true;                         /* a hardware core given: the subsystem's core, or the codec digital's island */
	return true;
}

static bool
prm_clock(uint32_t clock, uint32_t hz)
{
	struct hakios_apr_answer answer;
	char what[48];
	uint32_t at;

	rb_reset();
	at = rb_param_begin(GPR_PORT_PRM, PARAM_RSC_AUDIO_HW_CLK);
	rb_put32(1);                                 /* one clock */
	rb_put32(clock);
	rb_put32(hz);
	rb_put32(1);                                 /* not coupled to another */
	rb_put32(0);
	rb_param_end(at);
	snprintf(what, sizeof(what), "the clock %#x at %u Hz", clock, hz);
	say("the resource manager: %s\n", what);
	if (!command(what, GPR_PORT_PRM, OP_PRM_REQUEST, OP_PRM_REQUESTED, 2000, &answer)) {
		return false;
	}
	return prm_taken(&answer, PARAM_RSC_AUDIO_HW_CLK, what);
}

/* ---- the macros ----------------------------------------------------------------------------------------------------- */

static bool
blocks_from_board(void)
{
	const struct hakios_board *board = hakios_board();

	if (board->lpass.va_macro == 0 || board->lpass.tx_macro == 0) {
		say("the SoC file does not say where the VA and the TX macros are (lpass { })\n");
		return false;
	}
	va.base = ml_io_map(board->lpass.va_macro, 0x2000);
	tx.base = ml_io_map(board->lpass.tx_macro, 0x2000);
	if (va.base == 0 || tx.base == 0) {
		say("the macros would not map\n");
		return false;
	}
	return true;
}

static bool
prm_all(void)
{
	const struct hakios_board *board = hakios_board();
	unsigned given = 0, asked = 0;

	for (unsigned i = 0; i < board->microphones.core_count && i < MIC_PRM_MOST; i++) {
		asked++;
		given += prm_core(board->microphones.cores[i]);
		sleep_ms(20);
	}
	for (unsigned i = 0; i < board->microphones.clock_count && i < MIC_PRM_MOST; i++) {
		asked++;
		given += prm_clock(board->microphones.clocks[i][0], board->microphones.clocks[i][1]);
		sleep_ms(20);
	}
	if (asked == 0) {
		say("the board says nothing is to be asked of the resource manager (mic { } prm-cores, prm-clocks)\n");
		return false;
	}
	say("the resource manager: %u of %u asks %s\n", given, asked, given == asked ? "ACCEPTED" : "REFUSED OR UNANSWERED");
	return given == asked;
}

/* What the macros are before anything is written (a look, mic=1): said, each register. */
static void
look(void)
{
	say("%s: core id %#x %#x %#x %#x; its core clock %#x, frame counter %#x, SoundWire control %#x\n", va.name,
	    rd(va.base + VA_CORE_ID_0), rd(va.base + VA_CORE_ID_0 + 4), rd(va.base + VA_CORE_ID_0 + 8), rd(va.base + VA_CORE_ID_0 + 12),
	    rd(va.base + VA_MCLK_CONTROL), rd(va.base + VA_FS_CNT_CONTROL), rd(va.base + VA_SWR_CONTROL));
	say("VA macro: DMIC clocks %#x %#x %#x %#x, the DMIC reset %#x; the TX macro: core clock %#x, frame counter %#x, the path's clock %#x\n",
	    rd(va.base + VA_DMIC_CTL(0)), rd(va.base + VA_DMIC_CTL(1)), rd(va.base + VA_DMIC_CTL(2)), rd(va.base + VA_DMIC_CTL(3)),
	    rd(va.base + VA_RESET_ALL_DMICS), rd(tx.base + TX_MCLK_CONTROL), rd(tx.base + TX_FS_CNT_CONTROL), rd(tx.base + TX_FREQ_MCLK));
	say("TX macro decimator %u: mux %#x %#x; path %#x %#x %#x %#x\n", mic_dec, rd(tx.base + TX_DEC_MUX_CFG0(mic_dec)),
	    rd(tx.base + TX_DEC_MUX_CFG1(mic_dec)), rd(tx.base + TX_PATH_CTL(mic_dec)), rd(tx.base + TX_PATH_CFG(mic_dec)),
	    rd(tx.base + TX_PATH_GAIN(mic_dec)), rd(tx.base + TX_PATH_HPF(mic_dec)));
}

/* The decimator listening to its DMIC: as Linux's tx_macro_enable_dec() has it for a DMIC, and K90's driver. */
static void
dec_on(void)
{
	wr(tx.base + TX_DEC_MUX_CFG1(mic_dec), rd(tx.base + TX_DEC_MUX_CFG1(mic_dec)) & ~3u);
	wr(tx.base + TX_DEC_MUX_CFG0(mic_dec), (rd(tx.base + TX_DEC_MUX_CFG0(mic_dec)) & ~0xffu) | (mic_mux << 4));
	wr(tx.base + TX_PATH_CFG(mic_dec), (1u << 7) | (2u << 5));       /* a DMIC, the filter at 150 Hz */
	wr(tx.base + TX_PATH_CTL(mic_dec), (1u << 5) | 4u);               /* clock on, 48 kHz, unmuted */
	wr(tx.base + TX_PATH_HPF(mic_dec), 0);
	OSMemoryBarrier();
	sleep_ms(1);
	wr(tx.base + TX_PATH_HPF(mic_dec), 2);
	sleep_ms(1);
	wr(tx.base + TX_PATH_HPF(mic_dec), 0);
	wr(tx.base + TX_PATH_HPF(mic_dec), 1);
	sleep_ms(6);
	wr(tx.base + TX_PATH_GAIN(mic_dec), 0);                           /* 0 dB */
	dec_up = true;
}

static void
dec_off(void)
{
	if (!dec_up) {
		return;
	}
	dec_up = false;
	wr(tx.base + TX_PATH_CTL(mic_dec), rd(tx.base + TX_PATH_CTL(mic_dec)) | (1u << 4));
	wr(tx.base + TX_PATH_CTL(mic_dec), rd(tx.base + TX_PATH_CTL(mic_dec)) & ~(1u << 5));
}

/* The DMIC's clock (the VA macro gives all the DMIC pairs theirs), the frame generators of both macros. */
static void
clocks_on(void)
{
	uint32_t bypass = mic_v41 ? 0x80u : 0;

	wr(va.base + VA_MCLK_CONTROL, rd(va.base + VA_MCLK_CONTROL) | 1u);
	wr(va.base + VA_FS_CNT_CONTROL, bypass | 3u);
	wr(va.base + VA_FS_CNT_CONTROL, bypass | 1u);
	wr(va.base + VA_FS_BROADCAST, rd(va.base + VA_FS_BROADCAST) | 2u);
	wr(va.base + VA_RESET_ALL_DMICS, rd(va.base + VA_RESET_ALL_DMICS) & ~(1u << 7));
	wr(va.base + VA_DMIC_CTL(mic_dmic / 2), (mic_div << 1) | 1u);     /* its pair's clock, the even one of it */
	/* (as Linux's tx_macro_mclk_enable() writes it: 1 for the 9.6 MHz.  On this SoC the bit reads 0 after the write and after
	 * three more (run 465): written as Linux writes it, and not read again) */
	wr(tx.base + TX_FREQ_MCLK, rd(tx.base + TX_FREQ_MCLK) | 1u);
	wr(tx.base + TX_MCLK_CONTROL, rd(tx.base + TX_MCLK_CONTROL) | 1u);
	wr(tx.base + TX_FS_CNT_CONTROL, bypass | 3u);
	wr(tx.base + TX_FS_CNT_CONTROL, bypass | 1u);
	wr(tx.base + TX_FS_BROADCAST, rd(tx.base + TX_FS_BROADCAST) | 2u);
	/* the SoundWire's side of the TX macro, as Linux has it: what its probe leaves in the first path and in the two clocks of
	 * the SoundWire's microphones, and the clock itself (its swclk_gate_enable(): CDC_TX_CLK_RST_CTRL_SWR_CONTROL's bit 0).
	 * Until run 456 none of the three was written here, and the decimator heard nothing of the bus */
	wr(tx.base + TX_PATH_SEC7(0), 0x0a);
	wr(tx.base + TX_SWR_AMIC_CTL(0), 0);
	wr(tx.base + TX_SWR_AMIC_CTL(1), 0);
	wr(tx.base + TX_SWR_CONTROL, rd(tx.base + TX_SWR_CONTROL) | 1u);
	OSMemoryBarrier();
	clocks_up = true;
	say("the clocks: the VA macro's core clock %#x, frame counter %#x, DMIC %u's %#x; the TX macro's core clock %#x, frame counter %#x, SoundWire clock %#x\n",
	    rd(va.base + VA_MCLK_CONTROL), rd(va.base + VA_FS_CNT_CONTROL), mic_dmic, rd(va.base + VA_DMIC_CTL(mic_dmic / 2)),
	    rd(tx.base + TX_MCLK_CONTROL), rd(tx.base + TX_FS_CNT_CONTROL), rd(tx.base + TX_SWR_CONTROL));
}

static void
clocks_off(void)
{
	if (!clocks_up || codec_held) {
		return;
	}
	clocks_up = false;
	wr(va.base + VA_DMIC_CTL(mic_dmic / 2), rd(va.base + VA_DMIC_CTL(mic_dmic / 2)) & ~1u);
	wr(tx.base + TX_FS_CNT_CONTROL, rd(tx.base + TX_FS_CNT_CONTROL) & ~1u);
	wr(tx.base + TX_SWR_CONTROL, rd(tx.base + TX_SWR_CONTROL) & ~1u);
	wr(tx.base + TX_MCLK_CONTROL, rd(tx.base + TX_MCLK_CONTROL) & ~1u);
	wr(va.base + VA_FS_CNT_CONTROL, rd(va.base + VA_FS_CNT_CONTROL) & ~1u);
	wr(va.base + VA_MCLK_CONTROL, rd(va.base + VA_MCLK_CONTROL) & ~1u);
}

/* ---- the graphs ----------------------------------------------------------------------------------------------------- */

struct reach_mod {
	uint32_t module, iid, inputs, outputs;
};
struct reach_link {
	uint32_t from, to;
};

/* A whole graph-open command: the subgraph's properties, its container's, the module list, the modules' ports and the
 * links (K90's form, byte for byte).  Sent to the manager's port. */
static bool
graph_open(const char *what, uint32_t sg, uint32_t dir, const struct reach_mod *mods, unsigned n_mods,
    const struct reach_link *links, unsigned n_links)
{
	uint32_t at;

	rb_reset();
	at = rb_param_begin(1, 0x08001001);          /* the subgraph's properties */
	rb_put32(1); rb_put32(sg);
	rb_put32(3);
	rb_put32(0x0800100e); rb_put32(4); rb_put32(2);
	rb_put32(0x0800100f); rb_put32(4); rb_put32(dir);
	rb_put32(0x08001010); rb_put32(4); rb_put32(2);   /* the record scenario */
	rb_param_end(at);
	at = rb_param_begin(1, 0x08001000);          /* its container's */
	rb_put32(1); rb_put32(sg);
	rb_put32(4);
	rb_put32(0x08001011); rb_put32(8); rb_put32(1); rb_put32(0x0b001001);
	rb_put32(0x08001012); rb_put32(4); rb_put32(4);   /* its place in the graph */
	rb_put32(0x08001013); rb_put32(4); rb_put32(8192);
	rb_put32(0x08001014); rb_put32(4); rb_put32(2);
	rb_param_end(at);
	at = rb_param_begin(1, 0x08001002);          /* the modules */
	rb_put32(1); rb_put32(sg);
	rb_put32(sg);
	rb_put32(n_mods);
	for (unsigned i = 0; i < n_mods; i++) {
		rb_put32(mods[i].module);
		rb_put32(mods[i].iid);
	}
	rb_param_end(at);
	at = rb_param_begin(1, 0x08001003);          /* their ports */
	rb_put32(n_mods);
	for (unsigned i = 0; i < n_mods; i++) {
		rb_put32(mods[i].iid);
		rb_put32(1);
		rb_put32(0x08001015);
		rb_put32(8);
		rb_put32(mods[i].inputs);
		rb_put32(mods[i].outputs);
	}
	rb_param_end(at);
	if (n_links != 0) {
		at = rb_param_begin(1, 0x08001004);      /* the links */
		rb_put32(n_links);
		for (unsigned i = 0; i < n_links; i++) {
			rb_put32(links[i].from);
			rb_put32(1);
			rb_put32(links[i].to);
			rb_put32(2);
		}
		rb_param_end(at);
	}
	return command(what, GPR_PORT_APM, OP_GRAPH_OPEN, 0, MIC_WAIT_MS, NULL);
}

/* One of the graph commands on a subgraph: prepare, start, stop, close.  A graph command issued while the DSP still
 * drains the previous transition answers with a status; the same one succeeds on retry (K90): three tries. */
static bool
graph_cmd(const char *what, uint32_t opcode, uint32_t sg)
{
	uint32_t at;

	for (unsigned attempt = 0; attempt < 3; attempt++) {
		rb_reset();
		at = rb_param_begin(1, 0x08001005);
		rb_put32(1);
		rb_put32(sg);
		rb_param_end(at);
		if (command(what, GPR_PORT_APM, opcode, 0, MIC_WAIT_MS, NULL)) {
			return true;
		}
		if (attempt < 2) {
			sleep_ms(60);
		}
	}
	return false;
}

static bool
graphs_on(void)
{
	static const struct reach_mod mic_mods[] = {
		{ MOD_CODEC_DMA_SOURCE, IID_MIC_SOURCE, 0, 1 }
	};
	static const struct reach_mod cap_mods[] = {
		{ MOD_RD_SHMEM, IID_CAP_SHMEM, 1, 0 },
		{ MOD_PCM_ENC, IID_CAP_ENC, 1, 1 },
		{ MOD_PCM_CNV, IID_CAP_CNV, 1, 1 },
		{ MOD_MFC, IID_CAP_MFC, 1, 1 }
	};
	static const struct reach_link cap_links[] = {
		{ IID_MIC_SOURCE, IID_CAP_MFC },
		{ IID_CAP_MFC, IID_CAP_CNV },
		{ IID_CAP_CNV, IID_CAP_ENC },
		{ IID_CAP_ENC, IID_CAP_SHMEM }
	};
	struct hakios_apr_answer answer = { 0 };
	char what[160];
	uint32_t at, bytes = 0;

	/* 1. the memory the DSP writes its periods into, mapped for it: the map's payload rides BARE behind the GPR header -- no
	 *    command wrapper, which is what every other command here has -- and its address is the memory's as the DSP is to know it,
	 *    the stream's bits in 32..35 included, as the reads carry it (K90's way with both; the sound's map goes by the address
	 *    without them).  Taken for a plain physical one once, the microphone said "no memory" with the memory had (2026-11-25) */
	if (!hakios_audio_dsp_memory(&mic_memory, &mic_address, &bytes) || bytes < MIC_PERIODS * 4096) {
		say("no memory the DSP can see\n");
		return false;
	}
	memory_taken = true;
	if (mic_mapped) {
		/* (mapped before in this run, and the map stays with the DSP: asked a second time of the same memory the manager says
		 * "failed" -- the second combination of a sweep, the OnePlus 13, 2026-11-25 --, so it is not) */
		if (mic_address != mapped_address) {
			say("the memory the DSP is given has moved (now %#llx, was %#llx): STOPPED\n", mic_address, mapped_address);
			return false;
		}
		say("our %u KB at %#llx keep the DSP's handle %#x\n", MIC_PERIODS * 4, mic_address, map_handle);
	} else {
		rb_at = 0;
		bzero(rb, sizeof(rb));
		rb_put16(3); rb_put16(1); rb_put32(0);
		rb_put32((uint32_t)mic_address);
		rb_put32((uint32_t)(mic_address >> 32));
		rb_put32(MIC_PERIODS * 4096);
		if (!send("our periods, mapped for the DSP (the manager's memory map)", GPR_PORT_APM, OP_MEM_MAP, OP_MEM_MAP_DONE,
		    MIC_WAIT_MS, &answer)) {
			return false;
		}
		mic_mapped = true;
		mapped_address = mic_address;
		map_handle = answer.words[0];
		say("our %u KB at %#llx (the DSP's address of it) are the DSP's handle %#x\n", MIC_PERIODS * 4, mic_address, map_handle);
	}

	/* 2. the microphones' subgraph, and the codec DMA interface as Linux's audioreach_codec_dma_set_media_format has it */
	if (!graph_open("the microphones' subgraph (the codec DMA source)", SG_MIC, 1, mic_mods, 1, NULL, 0)) {
		return false;
	}
	graphs_opened |= 1;
	rb_reset();
	at = rb_param_begin(IID_MIC_SOURCE, PARAM_CODEC_DMA_INTF_CFG);
	rb_put32(mic_lpaif);
	rb_put32(mic_intf);
	rb_put32(1u << mic_dec);                /* the decimator's channel */
	rb_param_end(at);
	at = rb_param_begin(IID_MIC_SOURCE, PARAM_HW_EP_FRAME_SIZE_FACTOR);
	rb_put32(1);
	rb_param_end(at);
	at = rb_param_begin(IID_MIC_SOURCE, PARAM_HW_EP_MF);
	rb_put32(MIC_RATE);
	rb_put16(16);
	rb_put16(1);
	rb_put32(1);
	rb_param_end(at);
	at = rb_param_begin(IID_MIC_SOURCE, PARAM_HW_EP_POWER_MODE_CFG);
	rb_put32(0);
	rb_param_end(at);
	snprintf(what, sizeof(what), "the codec DMA interface (LPAIF %u, interface %u, decimator %u's channel; 48 kHz, 16 bits, one channel)",
	    mic_lpaif, mic_intf, mic_dec);
	if (!command(what, GPR_PORT_APM, OP_SET_CFG, 0, MIC_WAIT_MS, NULL)) {
		return false;
	}

	/* 3. the capture subgraph */
	if (!graph_open("the capture subgraph (the reader, the encoder, the converter, the multi-format converter)", SG_CAPTURE, 1, cap_mods, 4,
	    cap_links, 4)) {
		return false;
	}
	graphs_opened |= 2;
	rb_reset();
	at = rb_param_begin(IID_CAP_MFC, PARAM_MFC_OUTPUT_MEDIA_FORMAT);
	rb_put32(MIC_RATE);
	rb_put16(16);
	rb_put16(1);
	rb_put16(1);
	rb_put16(0);
	rb_param_end(at);
	if (!command("the converter's output (48 kHz, 16 bits, one channel)", GPR_PORT_APM, OP_SET_CFG, 0, MIC_WAIT_MS, NULL)) {
		return false;
	}
	rb_reset();
	for (unsigned i = 0; i < 2; i++) {
		at = rb_param_begin(i == 0 ? IID_CAP_CNV : IID_CAP_ENC, PARAM_PCM_OUTPUT_FORMAT_CFG);
		rb_put32(1); rb_put32(0x09001000); rb_put32(17);
		rb_put16(16); rb_put16(1); rb_put16(16); rb_put16(15);
		rb_put16(1); rb_put16(1); rb_put16(0); rb_put16(1);
		rb_put8(1);
		rb_param_end(at);
	}
	return command("the converter's and the encoder's formats (16-bit Q15, interleaved, one channel)", GPR_PORT_APM, OP_SET_CFG, 0,
	    MIC_WAIT_MS, NULL);
}

/* what is started is stopped, the capture's first; what is opened is closed, the capture's first: nothing else */
static void
graphs_off(void)
{
	if (graphs_started & 2) {
		(void)graph_cmd("the capture subgraph stopped", OP_GRAPH_STOP, SG_CAPTURE);
	}
	if (graphs_started & 1) {
		(void)graph_cmd("the microphones' subgraph stopped", OP_GRAPH_STOP, SG_MIC);
	}
	graphs_started = 0;
	if (graphs_opened & 2) {
		(void)graph_cmd("the capture subgraph closed", OP_GRAPH_CLOSE, SG_CAPTURE);
	}
	if (graphs_opened & 1) {
		(void)graph_cmd("the microphones' subgraph closed", OP_GRAPH_CLOSE, SG_MIC);
	}
	graphs_opened = 0;
}

/* ---- the reads: four in flight, their DONEs harvested ---------------------------------------------------------------- */

static volatile uint32_t read_ready, read_errors, reads_done;
static volatile uint32_t read_bytes[MIC_PERIODS];

/* the stream's bits, where the address a read carries has them (32..35: board/sound.c's AUDIO_STREAM_BITS); a DONE's address is
 * compared without them, whichever way the DSP gives it back */
#define MIC_STREAM_BITS         0xf00000000ull
#define MIC_PLAIN(address)      ((address) & ~MIC_STREAM_BITS)

static bool
mic_events(__unused uint8_t service, uint16_t port, uint32_t opcode, uint32_t token, const uint32_t *payload, uint32_t length)
{
	uint32_t slot = token & ~READ_TOKEN;
	uint64_t address;


	if (port != IID_CAP_SHMEM || (token & READ_TOKEN) == 0 || slot >= MIC_PERIODS) {
		return false;
	}
	if (opcode != OP_READ_BUF_DONE) {
		read_errors++;
		OSBitOrAtomic(1u << slot, &read_ready);
		read_bytes[slot] = 0;
		return true;
	}
	/* (the payload: {status, the address, the map's handle, the bytes, ...}, as the write's DONE carries them) */
	address = ((uint64_t)payload[2] << 32) | payload[1];
	if (length < 56 || payload[0] != 0 || payload[3] != map_handle || payload[4] > MIC_PERIOD_BYTES || (payload[4] & 1) ||
	    payload[13] != 0 || MIC_PLAIN(address) != MIC_PLAIN(mic_address) + (uint64_t)slot * 4096) {
		read_errors++;
		read_bytes[slot] = 0;
		if (read_errors <= 4) {
			say("a read's DONE not as it should be (the first four are said): status %#x, address %#llx (slot %u's is %#llx), "
			    "handle %#x (ours %#x), %u bytes, word 13 %#x\n", payload[0], address, slot, mic_address + (uint64_t)slot * 4096,
			    payload[3], map_handle, payload[4], payload[13]);
		}
	} else {
		read_bytes[slot] = payload[4];
	}
	reads_done++;
	OSBitOrAtomic(1u << slot, &read_ready);
	return true;
}

/* One period asked for: eight words {the address, the map's handle, the bytes, nothing of metadata}, not waited for (K90's
 * form: ten words were answered at once with status 2, a bad parameter -- 2543 of 2547 reads, the OnePlus 13, 2026-11-25). */
static bool
read_ask(uint32_t period)
{
	uint32_t w[8] = { 0 };
	uint64_t at = mic_address + 4096 * period;

	w[0] = (uint32_t)at;
	w[1] = (uint32_t)(at >> 32);
	w[2] = map_handle;
	w[3] = MIC_PERIOD_BYTES;
	return hakios_adsp_gpr_to(MIC_SRC_PORT, IID_CAP_SHMEM, READ_TOKEN | period, OP_READ_BUF, w, sizeof(w), 0, NULL);
}

static bool
graphs_start(void)
{
	hakios_adsp_apr_events_second(mic_events);
	if (!graph_cmd("the microphones' subgraph prepared", OP_GRAPH_PREPARE, SG_MIC) ||
	    !graph_cmd("the capture subgraph prepared", OP_GRAPH_PREPARE, SG_CAPTURE) ||
	    !graph_cmd("the capture subgraph started", OP_GRAPH_START, SG_CAPTURE)) {
		return false;
	}
	graphs_started |= 2;                           /* (started: to be stopped, whatever comes of the rest) */
	if (!graph_cmd("the microphones' subgraph started", OP_GRAPH_START, SG_MIC)) {
		return false;
	}
	graphs_started |= 1;
	return true;
}

static void
graphs_stop(void)
{
	graphs_off();
	hakios_adsp_apr_events_second(NULL);
}

/* ---- mic=4: the microphone for Darwin ------------------------------------------------------------------------------- */

/*
 * What the microphone hears goes into a ring, and /dev/hakios-mic gives it to Darwin's audio server (as board/mic.c's):
 * 16-bit samples, one channel, 48 kHz.  The path is up only while the device is open, and a read never waits: it gives
 * what has come, keeping the reader about 40 ms behind the DSP (it comes in 20 ms periods), and nothing until that much
 * is there; the audio server makes up the rest with silence.
 */
#define RING_FRAMES             16384           /* 341 ms; a power of two */
#define RING_KEEP               1920            /* 40 ms: how far behind the DSP a reader is kept */
#define RING_MOST               4800            /* 100 ms: more than this waiting, and the oldest is skipped */

static int16_t *ring;
static volatile uint64_t ring_written;          /* frames put into the ring since the device was made */
static uint64_t ring_read;                      /* frames taken from it (one reader: the audio server) */
static bool ring_primed;                        /* the reader is RING_KEEP behind; false after it ran dry */
static uint64_t ring_skipped, ring_dry;         /* frames skipped, reads that found too little: said when Darwin stops */
static volatile uint32_t darwin_wants;          /* the device is open */

static void
ring_put(const int16_t *samples, uint32_t count)
{
	uint64_t at = ring_written;

	for (uint32_t i = 0; i < count; i++) {
		ring[(at + i) % RING_FRAMES] = samples[i];
	}
	__atomic_store_n(&ring_written, at + count, __ATOMIC_RELEASE);
}

static int
mic_dev_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint64_t written = __atomic_load_n(&ring_written, __ATOMIC_ACQUIRE), avail, want;
	int error = 0;
	bool dry;

	if (ring == NULL || uio_resid(uio) < 2) {
		return 0;
	}
	want = (uint64_t)uio_resid(uio) / 2;
	avail = written - ring_read;
	if (avail > RING_MOST) {
		ring_skipped += avail - RING_KEEP;
		ring_read = written - RING_KEEP;
		avail = RING_KEEP;
	}
	if (!ring_primed && avail < RING_KEEP) {
		return 0;
	}
	dry = avail < want;
	while (want > 0 && avail > 0) {
		uint64_t at = ring_read % RING_FRAMES, n = want < avail ? want : avail;

		n = n < RING_FRAMES - at ? n : RING_FRAMES - at;
		error = uiomove((caddr_t)&ring[at], (int)(n * 2), uio);
		if (error != 0) {
			return error;
		}
		ring_read += n;
		want -= n;
		avail -= n;
	}
	ring_dry += dry;
	ring_primed = !dry;
	return 0;
}

static int
mic_dev_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	darwin_wants = 1;
	return 0;
}

/* (on the last close) */
static int
mic_dev_close(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	darwin_wants = 0;
	return 0;
}

static const struct cdevsw mic_cdevsw = {
	.d_open = mic_dev_open, .d_close = mic_dev_close, .d_read = mic_dev_read, .d_write = eno_rdwrt,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

static void path_dump(void);

static void dec_corner_back(const char *when);

/* ---- listening ------------------------------------------------------------------------------------------------------ */

/*
 * The capture run, read for mic_secs (for Darwin: while Darwin has the device open): how loud it is every second (for
 * Darwin: the first three, then every 30th); into the recording with rec_sound_mic=1; for Darwin into the ring.  False if
 * it broke off: a read that could not be sent, nothing with samples in it for 1.5 s, or reads that keep being refused.
 */
static bool
listen(bool for_darwin)
{
	uint32_t frames = 0, seconds = 0, peak = 0, periods = 0, empty = 0, refused = 0;
	uint32_t patterned = 0, rails = 0, zeros = 0;
	uint32_t frames_of_last_second = 0, patterned_of_last_second = 0, rails_of_last_second = 0, zeros_of_last_second = 0;
	int64_t sum = 0;
	uint64_t squares = 0, heard_ms = 0;
	unsigned next = 0;
	uint64_t began = mach_absolute_time(), now, elapsed_ms;
	int16_t mono[MIC_PERIOD_FRAMES];
	int16_t stereo[2 * MIC_PERIOD_FRAMES];
	uint32_t tenth_rms[10], tenth_peaks[10], tenth_crossings[10];      /* the tenth being kept, and the second's ten */
	uint32_t tenth = 0, tenth_frames = 0, tenth_seconds = 0, tenth_peak = 0, tenth_crossing = 0;
	uint64_t tenth_square = 0;
	int16_t previous = 0;                 /* the sample before: for the zero crossings */
	char line[320];
	bool first_read = true;           /* the path's first read: what the DSP had not written yet holds the fill */

	read_ready = 0;
	reads_done = read_errors = 0;
	for (unsigned i = 0; i < MIC_PERIODS; i++) {
		read_bytes[i] = 0;
	}
	/* the slots filled with a pattern no microphone gives: a sample still of it, the DSP has written nothing there */
	for (unsigned p = 0; p < MIC_PERIODS; p++) {
		volatile int16_t *slot = (volatile int16_t *)(mic_memory + 4096 * p);

		for (unsigned i = 0; i < MIC_PERIOD_FRAMES; i++) {
			slot[i] = MIC_PATTERN;
		}
	}
	OSMemoryBarrier();
	for (unsigned p = 0; p < MIC_PERIODS; p++) {
		if (!read_ask(p)) {
			say("a read could not be sent\n");
			return false;
		}
	}
	if (for_darwin) {
		say("LISTENING for Darwin: %u reads of 20 ms given to the DSP\n", MIC_PERIODS);
	} else {
		say("LISTENING: %u reads of 20 ms given to the DSP; for %u s\n", MIC_PERIODS, mic_secs);
	}
	for (;;) {
		absolutetime_to_nanoseconds(mach_absolute_time() - began, &now);
		elapsed_ms = now / NSEC_PER_MSEC;
		if ((for_darwin ? !darwin_wants : elapsed_ms >= mic_secs * 1000ull) || stopping || broken) {
			break;
		}
		/* nothing with samples in it for 1.5 s: no read has come back, or the reads come back empty or refused */
		if (elapsed_ms - heard_ms > 1500) {
			if (reads_done == 0) {
				say("NO READ HAS COME BACK in 1.5 s (%u errors)\n", read_errors);
			} else if (refused != 0) {
				say("THE READS ARE REFUSED (%u of %u): STOPPED\n", refused, reads_done);
			} else {
				say("NOTHING HEARD in 1.5 s (%u reads came back, %u empty): STOPPED\n", reads_done, empty);
			}
			return false;
		}
		if (!(read_ready & (1u << next))) {
			sleep_ms(2);
			continue;
		}
		OSBitAndAtomic(~(1u << next), &read_ready);
		{
			/* the window is the shared memory's: device memory, read a half-word at a time */
			volatile int16_t *hw = (volatile int16_t *)(mic_memory + 4096 * next);
			uint32_t got = read_bytes[next] / 2;

			got = got > MIC_PERIOD_FRAMES ? MIC_PERIOD_FRAMES : got;
			/* (the path's first read holds what the DSP had not written yet: the fill's pattern, 32 samples in runs 463 to
			 * 466 -- a click at the start of every recording, 30241 in the file of 466 --; that read is dropped, and said) */
			if (first_read) {
				uint32_t still = 0;

				for (uint32_t i = 0; i < got; i++) {
					still += hw[i] == MIC_PATTERN;
				}
				first_read = false;
				if (still != 0) {
					say("the path's first read holds %u of the fill's samples: it is dropped\n", still);
					got = 0;
				}
			}
			if (got == 0 && read_errors != 0) {
				refused++;
			}
			empty += got == 0;
			if (got > 0) {
				heard_ms = elapsed_ms;
			}
			if (corner_back && ++corner_periods >= MIC_CORNER_PERIODS) {
				corner_back = false;
				dec_corner_back("300 ms after the path came up");
			}
			for (uint32_t i = 0; i < got; i++) {
				int16_t v = hw[i];
				uint32_t a = (uint32_t)(v < 0 ? -v : v);

				mono[i] = v;
				patterned += v == MIC_PATTERN;
				rails += v == -32768 || v == 32767;
				zeros += v == 0;
				sum += v;
				squares += (uint64_t)((int64_t)v * v);
				peak = a > peak ? a : peak;
			}
			frames += got;
			if (for_darwin) {
				ring_put(mono, got);
			}
			if (for_darwin && mic_tenths != 0) {
				/* (EXPERIMENT, when the mic_tenths boot-argument is on; run 461: is the film's tone in the microphone's samples at all?
				 * A line a second: each tenth's rms, peak and zero crossings -- twice a tone's hertz, so the film's 660 Hz gives 132 a tenth) */
				for (uint32_t i = 0; i < got; i++) {
					int16_t v = mono[i];
					uint32_t a = (uint32_t)(v < 0 ? -v : v);

					tenth_square += (uint64_t)((int64_t)v * v);
					tenth_peak = a > tenth_peak ? a : tenth_peak;
					tenth_crossing += (v < 0) != (previous < 0);
					previous = v;
					if (++tenth_frames >= MIC_RATE / 10) {
						uint64_t mean = tenth_square / tenth_frames;
						uint32_t r = 0;
						int at;

						while ((uint64_t)(r + 1) * (r + 1) <= mean) {
							r++;
						}
						tenth_rms[tenth] = r;
						tenth_peaks[tenth] = tenth_peak;
						tenth_crossings[tenth] = tenth_crossing;
						tenth = (tenth + 1) % 10;
						tenth_frames = 0;
						tenth_square = 0;
						tenth_peak = tenth_crossing = 0;
						if (tenth == 0) {
							at = snprintf(line, sizeof(line), "Darwin's second %u by tenths: rms", ++tenth_seconds);
							for (unsigned k = 0; k < 10 && at > 0 && at < (int)sizeof(line); k++) {
								at += snprintf(line + at, sizeof(line) - at, " %u", tenth_rms[k]);
							}
							at = at > 0 && at < (int)sizeof(line) ? at + snprintf(line + at, sizeof(line) - at, "; peaks") : (int)sizeof(line) - 1;
							for (unsigned k = 0; k < 10 && at > 0 && at < (int)sizeof(line); k++) {
								at += snprintf(line + at, sizeof(line) - at, " %u", tenth_peaks[k]);
							}
							at = at > 0 && at < (int)sizeof(line) ? at + snprintf(line + at, sizeof(line) - at, "; crossings") : (int)sizeof(line) - 1;
							for (unsigned k = 0; k < 10 && at > 0 && at < (int)sizeof(line); k++) {
								at += snprintf(line + at, sizeof(line) - at, " %u", tenth_crossings[k]);
							}
							say("%s\n", line);
						}
					}
			}
			}
			if (hakios_audio_recording_mic()) {
				for (uint32_t i = 0; i < got; i++) {
					stereo[2 * i] = stereo[2 * i + 1] = mono[i];
				}
				hakios_audio_record_fed(stereo, got);
			}
		}
		periods++;
		if (!read_ask(next)) {
			say("period %u could not be asked for again: STOPPED\n", next);
			broken = true;
			break;
		}
		next = (next + 1) % MIC_PERIODS;
		if (frames >= MIC_RATE) {
			uint64_t mean_square = squares / frames;
			uint32_t rms = 0;
			int db10 = -999;

			while ((uint64_t)(rms + 1) * (rms + 1) <= mean_square) {
				rms++;
			}
			if (rms > 0) {
				/* 20 log10(rms / 32768), in tenths, by a table of halvings: good enough to tell loud from quiet */
				uint32_t r = rms;
				int tenths = 0;

				while (r < 16384) {
					r *= 2;
					tenths -= 60;   /* 6.02 dB a halving, near enough */
				}
				db10 = tenths - (int)((32768 - r) * 60 / 16384);
			}
			seconds++;
			if (for_darwin && mic_regdump == 2 && seconds == 1) {
				path_dump();                /* (EXPERIMENT: the path's registers as it runs) */
				}
			if (!for_darwin || seconds <= 3 || seconds % 30 == 0) {
				say("second %u: %u frames (%u periods, %u empty), level %d.%d dBFS (rms %u), peak %u, mean %lld; of the samples %u still "
				    "the fill's, %u at a rail, %u zero; reads %u, errors %u\n",
				    seconds, frames, periods, empty, db10 / 10, db10 < 0 ? -db10 % 10 : db10 % 10, rms, peak,
				    sum / (int64_t)frames, patterned, rails, zeros, reads_done, read_errors);
			}
			frames_of_last_second = frames;
			patterned_of_last_second = patterned;
			rails_of_last_second = rails;
			zeros_of_last_second = zeros;
			frames = periods = empty = peak = 0;
			patterned = rails = zeros = 0;
			sum = 0;
			squares = 0;
			refused = 0;
		}
	}
	/* what came after the last whole second is said of too, and decides nothing */
	if (frames != 0) {
		say("then %u frames more (%u periods, %u empty), mean %lld; of them %u still the fill's, %u at a rail, %u zero\n", frames, periods,
		    empty, sum / (int64_t)frames, patterned, rails, zeros);
	}
	/* (dead: what came was the fill's still, or one value at a rail or zero the whole second; the decision is the last whole
	 * second's -- a listen that did not get a whole second has none: on the OnePlus 13, 2026-11-26, a sweep told "SOMETHING IS
	 * HEARD" of three combinations that had brought 49 of the 50 periods of their second, every sample unlooked-at) */
	last_was_dead = patterned_of_last_second * 100 / (frames_of_last_second ? frames_of_last_second : 1u) >= 90 ||
	    rails_of_last_second * 100 / (frames_of_last_second ? frames_of_last_second : 1u) >= 90 ||
	    zeros_of_last_second * 100 / (frames_of_last_second ? frames_of_last_second : 1u) >= 90;
	last_second_whole = frames_of_last_second != 0;
	return !broken;
}

/* ---- the codec (a WCD9395): brought up by hand for its microphone bias --------------------------------------------------- */
/*
 * The stock software of this phone feeds its bottom microphone (DMIC2) from the codec's MIC BIAS1 (its mixer: "dmic3", that
 * path, takes "MIC BIAS1") and its back one (DMIC0) from MIC BIAS3 (its audio overlay), and with the codec in reset none of
 * them says anything (2026-11-25, a sweep: every sample at a
 * rail).  The codec hangs off the VA macro's SoundWire master (the tree's swrm@7630000: hardware 2.0, a register block of its
 * own for each execution environment -- ours the second, 0x1000 in), and is brought up as the vendor's wcd939x is: its supplies
 * from RPMh; its reset pin; the subsystem's four pins of the bus; the VA macro's SoundWire clock; the master; and over the bus
 * the codec's registers -- its identity said, its bias, its interrupts all masked (none is taken here), and MIC BIAS1 and
 * MIC BIAS3 at 2700 mV, the voltage the stock software has them.  Where everything is is the board's (mic { } codec-reset, codec-supplies,
 * codec-supply-mv; lpass { } va-swr, lpi, swr-tx-pins -- the clock's pin first).  Undone at the end, the last first.
 */
#define CODEC_TX_ID                 0x000e01170223ull   /* the codec's transmit half on the bus (the tree's wcd939x_tx_slave) */
#define CODEC_DEVICES               5                   /* the master's swr-num-dev: its devices are looked for at 1 to this */
#define CODEC_WR_DEPTH              16                  /* the write FIFO's depth */
#define CODEC_SSP                   48                  /* the sync signal's period: 9.6 MHz x 2 / (50 rows x 2 columns x 4 kHz) */
/*
 * The biases' voltage: 2700 mV, the phone's own (the compiled tree's qcom,cdc-micbias1..4-mv; the reference design's
 * sun-audio-overlay.dtsi says 1800, and is not what this phone carries).  Which microphone is fed by which is its audio
 * overlay's (dodge-23821-audio-sun-overlay.dtsi): TX DMIC2 and TX DMIC3 from MIC BIAS1 -- the bottom microphone is its
 * DMIC2 --, TX DMIC0 and TX DMIC1 from MIC BIAS3 -- the back microphone is its DMIC0.  Both biases are put on.  (Until
 * 2026-11-26 only MIC BIAS1 was: the back microphone's combinations had no supply.)  The register's code is (millivolts -
 * 1000) / 50.  (EXPERIMENT: boot-arg mic_bias_mv=N, 1000 to 2800.)
 */
#define CODEC_BIAS_MV_DEFAULT       2700          /* of itself (the phone's); the board's mic { } bias-mv, where it says one */
static unsigned codec_bias_mv = CODEC_BIAS_MV_DEFAULT;
#define LPI_STRIDE                  0x1000              /* the subsystem's pins: a page of registers each */
#define SWR_BYTES                   0x8000              /* the master: its registers to 0x1100, and a block of its own for each
 * environment at 0x4000 + 0x1000 n (ours, the second: 0x5000) */

/* the master's registers: Linux's swr-mstr-registers.h, the 2.0 ones (CONFIG_SWRM_VER_2P0), the block of environment 1 */
#define SWRM_COMP_HW_VERSION        0x0000
#define SWRM_COMP_CFG               0x0004
#define SWRM_LINK_MANAGER_EE        0x0018
#define SWRM_CMD_FIFO_CFG           0x0314
#define SWRM_ENUMERATOR_CFG         0x0500
#define SWRM_ENUMERATOR_DEV_ID_1(d) (0x0530 + 8 * (d))
#define SWRM_ENUMERATOR_DEV_ID_2(d) (0x0534 + 8 * (d))
#define SWRM_MCP_FRAME_CTRL_BANK0   0x101c
#define SWRM_MCP_CFG                0x1048
#define SWRM_MCP_SLV_STATUS         0x1090
#define SWRM_INTERRUPT_EN           0x5004
#define SWRM_INTERRUPT_CLEAR        0x5008
#define SWRM_CMD_FIFO_WR_CMD        0x5020
#define SWRM_CMD_FIFO_RD_CMD        0x5024
#define SWRM_CMD_FIFO_RD_FIFO       0x5040
#define SWRM_CMD_FIFO_STATUS        0x5050
#define SWRM_CLK_CTRL               0x5060
#define SWRM_LINK_STATUS            0x5064
#define SWRM_INTERRUPT_STATUS_MASK  0x1fdfd

/* the codec's registers: the vendor's wcd939x-registers.h, by the names Linux gives them */
#define WCD_SCP_INTR_STATUS_CLEAR   0x0040
#define WCD_SCP_INTR_MASK           0x0041
#define WCD_BIAS                    0x3001
#define WCD_MICB1                   0x3022
#define WCD_MICB2                   0x3023
#define WCD_MICB3                   0x3025
#define WCD_MICB4                   0x3026
#define WCD_VBG_FINE_ADJ            0x3029
#define WCD_MICB1_TEST_CTL_1        0x306b
#define WCD_MICB1_TEST_CTL_2        0x306c
#define WCD_MICB2_TEST_CTL_2        0x306f
#define WCD_MICB3_TEST_CTL_2        0x3072
#define WCD_MICB4_TEST_CTL_2        0x3075
#define WCD_MICB2_TEST_CTL_1        0x306e          /* with MICB1's (above) and MICB3's, MICB4's: the four biases' noise filters' resistors, bits 7 to 5 */
#define WCD_MICB3_TEST_CTL_1        0x3071
#define WCD_MICB4_TEST_CTL_1        0x3074
#define WCD_TX_3_4_TEST_BLK_EN2     0x308f          /* bit 0: the clock and the reset of the second front end's headset detection */
#define WCD_TX_FE_ICTRL_STG2MAIN_ULP 0x31df         /* bits 4 to 0: the current of the transmit front end's second stage */
#define WCD_TX_FE_ICTRL_STG2CASC_ULP 0x31e1         /* bits 7 to 4, 3 to 0: its cascaded stage's */
#define WCD_CDC_DMIC_CTL            0x345b          /* bit 1: the clock scaler of its DMICs */
#define WCD_E_CFG0                  0x3581          /* bit 0: idle stereo; bit 2: the noise cancelling off by itself */
#define WCD_CHIP_ID1                0x3402
#define WCD_CDC_ANA_CLK_CTL         0x3408
#define WCD_CDC_DIG_CLK_CTL         0x3409
#define WCD_CDC_ANA_TX_CLK_CTL      0x3417
#define WCD_INTR_MASK_0             0x346b              /* _1 at +1, _2 at +2 */

static struct block swr;                         /* the VA macro's SoundWire master */
static struct block rsc;                        /* RPMh's sequencer */
static vm_offset_t lpi_base, tlmm_base;
static unsigned rails_voted;                    /* how many of the codec's supplies are voted for */
static bool reset_released, pins_taken, master_taken, bias_taken, lpr_taken;
static uint32_t rail[4];                        /* what RPMh is told for each supply */
static uint32_t pins_found[4][2];               /* the bus pins' two registers, as they were found */
static uint8_t codec_device;                    /* the codec's number on the bus */
static uint8_t write_id, read_id;               /* the commands' ids: 0 to 14, and again */
static bool codec_blocks_mapped;                /* the codec's blocks: mapped once a run */

/* Where all of the codec's is, mapped once; false (and said) where the board does not tell */
static bool
codec_blocks(void)
{
	const struct hakios_board *B = hakios_board();
	bool told = true;

	if (codec_blocks_mapped) {
		return true;
	}
	if (B->mic.codec_reset == 0) {
		say("the board does not say the codec's reset pin (mic { } codec-reset)\n");
		told = false;
	}
	if (B->lpass.va_swr == 0) {
		say("the SoC file does not say where the SoundWire master the codec hangs off is (lpass { } va-swr)\n");
		told = false;
	}
	if (B->lpass.lpi == 0 || B->lpass.swr_tx_pin_count < 2) {
		say("the SoC file does not say where the subsystem's pins are, nor which of them are the bus's (lpass { } lpi, swr-tx-pins)\n");
		told = false;
	}
	if (B->microphones.codec_supply_count == 0) {
		say("the board does not say the codec's supplies (mic { } codec-supplies, codec-supply-mv)\n");
		told = false;
	}
	if (B->rpmh.cmd_db == 0 || B->rpmh.rsc == 0 || B->pins.tlmm == 0) {
		say("the SoC file does not say where the command database, the sequencer and the pins' block are (rpmh { }, pins { })\n");
		told = false;
	}
	if (!told) {
		return false;
	}
	tlmm_base = ml_io_map(B->pins.tlmm, 0x100000);
	lpi_base = ml_io_map(B->lpass.lpi, LPI_STRIDE * 16);
	swr.base = ml_io_map(B->lpass.va_swr, SWR_BYTES);
	rsc.base = ml_io_map(B->rpmh.rsc, B->rpmh.tcs_offset + 0x1000);
	if (tlmm_base == 0 || lpi_base == 0 || swr.base == 0 || rsc.base == 0) {
		say("the codec's blocks would not map\n");
		return false;
	}
	codec_blocks_mapped = true;
	return true;
}

/* The codec's supplies, asked of RPMh (on) or let go (off): three words each, as the stock regulator driver votes them -- the
 * voltage, the mode 7, enabled -- and the enable off. */
static bool
rails(bool on)
{
	const struct hakios_board *B = hakios_board();
	const char *problem = NULL;

	if (on) {
		static vm_offset_t db;                /* the command database, mapped once */

		if (db == 0) {
			db = ml_io_map(B->rpmh.cmd_db, B->rpmh.cmd_db_size);
		}
		if (db == 0 || !hakios_cmd_db_valid((const struct cmd_db_header *)db)) {
			say("the command database the SoC file names is not one\n");
			return false;
		}
		for (unsigned i = 0; i < B->microphones.codec_supply_count && i < 4; i++) {
			const char *name = B->microphones.codec_supplies[i];

			rail[i] = hakios_cmd_db_address((const struct cmd_db_header *)db, B->rpmh.cmd_db_size, name);
			say("the codec's supply %s (%u mV) is, for RPMh, at %#x\n", name, B->microphones.codec_supply_mv[i], rail[i]);
			if (rail[i] == 0) {
				return false;
			}
		}
		for (unsigned i = 0; i < B->microphones.codec_supply_count && i < 4; i++) {
			uint32_t address[3] = { rail[i], rail[i] + 8, rail[i] + 4 }, value[3] = { B->microphones.codec_supply_mv[i], 7, 1 };

			rails_voted = i + 1;               /* remembered even if RPMh does not answer: the request may have reached it */
			hakios_rpmh_lock();
			problem = hakios_rpmh_send_rsc(rsc.base, B->rpmh.tcs_offset, address, value, 3);
			hakios_rpmh_unlock();
			if (problem) {
				say("the codec's supply %s: RPMh: %s\n", B->microphones.codec_supplies[i], problem);
				return false;
			}
		}
	} else {
		for (unsigned i = rails_voted; i-- > 0;) {
			uint32_t address = rail[i] + 4, value = 0;

			hakios_rpmh_lock();
			(void)hakios_rpmh_send_rsc(rsc.base, B->rpmh.tcs_offset, &address, &value, 1);
			hakios_rpmh_unlock();
		}
		rails_voted = 0;
	}
	return true;
}

/* The codec's reset pin, as the vendor's pinctrl has its two states: held low (in reset) at 2 mA with nothing pulled, or
 * taken high at 6 mA.  Where the board says the pin is the subsystem's own (mic { } codec-reset-lpi: the Alldocube U880's,
 * 12 -- its tree's reset-gpios of the codec, on lpass_tlmm), it is one of the LPI controller's: its two registers as bus_pins()
 * knows them -- the first its function (none: a pin), its pull (none), its strength (2 mA) and its output, the second whether
 * it is an output and its level --; the pin's registers as they were found are put back when the codec is let go.
 * (The level is written first, so that the pin never drives the other value.) */
static uint32_t reset_found[2];
static bool reset_found_kept;

static void
codec_reset(bool release)
{
	const struct hakios_board *B = hakios_board();

	if (B->mic.codec_reset_lpi) {
		vm_offset_t pin = lpi_base + LPI_STRIDE * B->mic.codec_reset;

		if (!reset_found_kept) {
			reset_found[0] = rd(pin);
			reset_found[1] = rd(pin + 4);
			reset_found_kept = true;
		}
		wr(pin + 4, 2u | (release ? 1u : 0u));           /* an output, at the level */
		wr(pin, (reset_found[0] & ~0x3ffu) | 0x200u);     /* no pull, the pin's own function, 2 mA, an output */
		return;
	}
	{
		vm_offset_t pin = tlmm_base + 0x1000 * B->mic.codec_reset;

		wr(pin + 4, release ? 2u : 0u);                      /* the level first, so that the pin never drives the other */
		wr(pin, 1u << 9 | (release ? 2u : 0u) << 6);         /* an output: [9] output, [8:6] drive = mA / 2 - 1 */
	}
}

/* ... and the LPI pin's registers as they were found, when the codec is let go for good */
static void
codec_reset_pin_back(void)
{
	const struct hakios_board *B = hakios_board();

	if (reset_found_kept) {
		vm_offset_t pin = lpi_base + LPI_STRIDE * B->mic.codec_reset;

		reset_found_kept = false;
		wr(pin + 4, reset_found[1]);
		wr(pin, reset_found[0]);
	}
}

/*
 * The CPU subsystem kept from sleeping while the subsystem's own pins are touched: the stock's "lpass_core_hw_vote" on a
 * firmware with the sleep API (this phone's: the tree's qcom,prm says sleep-api-supported) is a request of the resource
 * manager's PARAM_ID_RSC_CPU_LPR with LPR_CPU_SS_SLEEP_DISABLED (its audio_prm.c, for pinctrl-lpi.c through
 * audio-ext-clk-up.c), made by its pin driver before it reaches a register.  Asked as the stock asks it, before the pins
 * here are touched.  (That the first read of one of these pins was a data abort, 2026-11-25, was no vote's doing: the pins'
 * kernel address was kept in 32 bits -- bus_pins().)  On a firmware without the sleep API that clock is the core LPASS,
 * among the board's prm-cores: the request is refused there, and said.
 */
static void
cpu_kept_awake(bool take)
{
	struct hakios_apr_answer answer;
	static const char asked[] = "the CPU subsystem kept from sleeping, for the subsystem's own pins (the resource manager's CPU_LPR)";
	uint32_t at;

	rb_reset();
	at = rb_param_begin(GPR_PORT_PRM, PARAM_RSC_CPU_LPR);
	rb_put32(1);                                 /* LPR_CPU_SS_SLEEP_DISABLED */
	rb_param_end(at);
	if (take) {
		lpr_taken = command(asked, GPR_PORT_PRM, OP_PRM_REQUEST, OP_PRM_REQUESTED, 2000, &answer) &&
		    prm_taken(&answer, PARAM_RSC_CPU_LPR, asked);
	} else if (lpr_taken) {
		lpr_taken = false;
		(void)command("the CPU subsystem may sleep again", GPR_PORT_PRM, OP_PRM_RELEASE, OP_PRM_RELEASED, 2000, &answer);
	}
}

/* The subsystem's pins of the bus, set for it or put back as they were found.  A pin's two registers are a page apart from
 * the next pin's: the first its function (bits 5:2: 1 is the bus's), its pull (1:0), its output (9) and its slew rate (12:11),
 * the second its direction (bit 1: an output).  As the stock software has them for the bus (its tx_swr_*_active states): function 1,
 * 2 mA, not outputs of the pin block, the slew rate (bits 12:11) left as found -- it writes none --; the clock's pin pulls down,
 * the first data line holds its level and the other two pull down.  The mainline's (sm8750.dtsi) differs in the pulls only. */
static bool
bus_pins(bool for_bus)
{
	const struct hakios_board *B = hakios_board();

	if (for_bus) {
		for (unsigned i = 0; i < B->lpass.swr_tx_pin_count && i < 4; i++) {
			vm_offset_t ctl = lpi_base + LPI_STRIDE * B->lpass.swr_tx_pins[i];   /* (the kernel's address, 64 bits: in 32
			                                                                         * it lost its high ones, and the first
			                                                                         * read was a data abort: 2026-11-26) */

			pins_found[i][0] = rd(ctl);
			pins_found[i][1] = rd(ctl + 4);
			/* bits 9:0 ours -- the function, the pull, the drive, the output enable --, bits 12:11 the slew rate as found */
			wr(ctl, (pins_found[i][0] & ~0x3ffu) | 0x004u | (i == 1 ? 2u : 1u));
			wr(ctl + 4, 0);
		}
		pins_taken = true;
	} else if (pins_taken) {
		pins_taken = false;
		for (unsigned i = 0; i < B->lpass.swr_tx_pin_count && i < 4; i++) {
			vm_offset_t ctl = lpi_base + LPI_STRIDE * B->lpass.swr_tx_pins[i];

			wr(ctl, pins_found[i][0]);
			wr(ctl + 4, pins_found[i][1]);
		}
	}
	return true;
}

/*
 * The microphones' own pads, as the stock software has them while it records (sun-lpi.dtsi: cdc_dmic01_clk_active,
 * cdc_dmic01_data_active, cdc_dmic23_clk_active, cdc_dmic23_data_active, chosen through its msm-cdc-pinctrl): a pair's
 * clock pad function 1, 8 mA, driven high; its data pad function 1, 8 mA, an input (pinctrl-lpi.c's lpi_config_set: the
 * pull in bits 1:0, the function in 5:2, the strength in 8:6 as mA / 2 - 1, the output in bit 9; the direction, bit 1 of
 * the next register).  Until 2026-11-26 no microphone's pad was ever muxed by this driver (see bus_pins()), so no clock
 * reached one.  (EXPERIMENT: the pads' numbers are the SoC's, to go into lpass { } of the SoC's file.)
 */
#define DMIC_PADS               6               /* dmic01's, dmic23's and (EXPERIMENT) dmic45's clock and data */
static const uint8_t dmic_pads[DMIC_PADS] = { 6, 7, 8, 9, 12, 13 };   /* EXPERIMENT */
static unsigned mic_padmode;    /* EXPERIMENT, boot-arg mic_padmode=N: 0 as first written (0x2c4, 0xc4: no pull, bit 10 cleared);
                                 * 1 the stock driver's way of it -- read, change the function, the strength, the output, leave the rest
                                 * (0x6c5, 0x4c5 of a pad found at 0x401); 2 bit 10 as found, no pull (0x6c4, 0x4c4); 3 a pull-down
                                 * (0x2c5, 0xc5) */
static uint32_t dmic_pads_found[DMIC_PADS][2];
static bool dmic_pads_taken;

static void
dmic_pins(bool active)
{
	for (unsigned i = 0; i < DMIC_PADS; i++) {
		bool clock = (i & 1u) == 0;
		vm_offset_t ctl = lpi_base + LPI_STRIDE * dmic_pads[i];

		if (active && !dmic_pads_taken) {
			uint32_t was = rd(ctl);
			uint32_t keep = mic_padmode == 1u || mic_padmode == 2u ? was & 0xfffffc00u : 0u;   /* bit 10 and what is above it */
			uint32_t pull = mic_padmode == 1u ? (was & 3u) : mic_padmode == 3u ? 1u : 0u;

			dmic_pads_found[i][0] = was;
			dmic_pads_found[i][1] = rd(ctl + 4);
			wr(ctl, keep | pull | 0x004u | (3u << 6) | (clock ? 1u << 9 : 0u));
			wr(ctl + 4, clock ? 2u : 0u);
			say("the microphones' pad gpio%u (%s): was %#x %#x, now %#x %#x\n", dmic_pads[i], clock ? "a clock" : "a data",
			    dmic_pads_found[i][0], dmic_pads_found[i][1], rd(ctl), rd(ctl + 4));
		} else if (!active && dmic_pads_taken) {
			wr(ctl, dmic_pads_found[i][0]);
			wr(ctl + 4, dmic_pads_found[i][1]);
		}
	}
	dmic_pads_taken = active;
}

/*
 * EXPERIMENT (boot-arg mic_probe=1): what the pads themselves show.  Bit 0 of a pad's second register changes between reads
 * on a pad nobody writes (the OnePlus 13, 2026-11-26: gpio8 read 0x3 in one run and 0x2 in another), and K90's driver
 * reads it as the pad's level.  Each microphone pad is sampled 2000 times as it stands (function 1), and 2000 times
 * with its output let go -- a data pad's, and a clock pad's, as K90's driver parks one (function 0, no pull): a clock
 * that reaches its pad reads about half high, a live microphone's data line reads between the rails, a dead line 0 or
 * 2000.  The pad is put back as it was.
 */
static unsigned mic_probe;
static unsigned mic_codec;                  /* boot-arg mic_codec=1: with mic=1, the codec brought up on the bus, nothing listened to */

static void
pad_probe(void)
{
	for (unsigned i = 0; i < DMIC_PADS; i++) {
		vm_offset_t ctl = lpi_base + LPI_STRIDE * dmic_pads[i];
		uint32_t ctl_was = rd(ctl), dir_was = rd(ctl + 4);
		unsigned high = 0, high_parked = 0;

		for (unsigned s = 0; s < 2000; s++) {
			high += rd(ctl + 4) & 1u;
		}
		wr(ctl, ctl_was & ~(0x3fu | 0x200u));            /* function 0, no pull, nothing driven */
		wr(ctl + 4, dir_was & ~2u);                      /* an input */
		(void)rd(ctl + 4);
		for (unsigned s = 0; s < 2000; s++) {
			high_parked += rd(ctl + 4) & 1u;
		}
		wr(ctl, ctl_was);
		wr(ctl + 4, dir_was);
		say("the pad gpio%u (%s): %u of 2000 high as it is, %u of 2000 as a plain input; %#x %#x before, %#x %#x after\n",
		    dmic_pads[i], (i & 1u) == 0 ? "a clock" : "a data", high, high_parked, ctl_was, dir_was, rd(ctl), rd(ctl + 4));
	}
}

static uint32_t
swr_rd(uint32_t offset)
{
	return rd(swr.base + offset);
}

/* A write to the master, and the 50 us the vendor leaves after each of its writes */
static void
swr_put(uint32_t offset, uint32_t value)
{
	wr(swr.base + offset, value);
	sleep_us(50);
}

/* The VA macro's SoundWire clock (its frame generator and core clock are on: clocks_on()), and the master: Linux's
 * swrm_master_init() as it is on a 2.0 one, with the bus's frame 50 rows by 2 columns at a frame sync of 4 kHz. */
static bool
master_on(void)
{
	uint32_t control = rd(va.base + VA_SWR_CONTROL), cfg = (swr_rd(SWRM_MCP_CFG) & ~0x3e0000u) | 0x1fu << 17;
	bool linked = false;

	/* the macro's SoundWire control: the reset released, the clock on, the reset set again while it runs (the vendor's order) */
	wr(va.base + VA_SWR_CONTROL, control | 2u);
	wr(va.base + VA_SWR_CONTROL, control | 2u | 1u);
	wr(va.base + VA_SWR_CONTROL, (control | 1u) & ~2u);
	swr_put(SWRM_MCP_FRAME_CTRL_BANK0, 1u << 3 | (CODEC_SSP - 1) << 16);
	swr_put(SWRM_ENUMERATOR_CFG, 1);                         /* the master finds the devices itself */
	swr_put(SWRM_MCP_CFG, cfg);                              /* no ping may follow 31 */
	swr_put(SWRM_CMD_FIFO_CFG, 3);                           /* three tries a command */
	swr_put(SWRM_LINK_MANAGER_EE, 1);                        /* ours is the second environment */
	swr_put(SWRM_COMP_CFG, 2);                               /* its interrupts: pulses */
	swr_put(SWRM_INTERRUPT_CLEAR, 0xffffffff);
	swr_put(SWRM_INTERRUPT_EN, SWRM_INTERRUPT_STATUS_MASK);
	swr_put(SWRM_COMP_CFG, 3);                               /* ... and on */
	swr_put(SWRM_CLK_CTRL, 1);                               /* the clock */
	for (unsigned i = 0; i < 100 && !linked; i++) {
		linked = swr_rd(SWRM_LINK_STATUS) & 1;
		if (!linked) {
			sleep_us(500);
		}
	}
	say("the SoundWire master at %#x: hardware version %#x; the link %s (the link status %#x)\n", hakios_board()->lpass.va_swr,
	    swr_rd(SWRM_COMP_HW_VERSION), linked ? "IS UP" : "DID NOT COME UP", swr_rd(SWRM_LINK_STATUS));
	if (!linked) {
		return false;
	}
	swr_put(SWRM_CMD_FIFO_CFG, swr_rd(SWRM_CMD_FIFO_CFG) | 0x80000000u);
	return true;
}

static void
master_off(void)
{
	swr_put(SWRM_COMP_CFG, 0);
	swr_put(SWRM_INTERRUPT_EN, 0);
	swr_put(SWRM_CLK_CTRL, 0);
	wr(va.base + VA_SWR_CONTROL, rd(va.base + VA_SWR_CONTROL) & ~3u);
}

/* A command to a device on the bus (SWR_REG_VAL_PACK): a register written; the FIFO waited for room (bits 12:8 of its status:
 * the commands in it). */
static bool
swr_write(uint8_t device, uint16_t reg, uint8_t value)
{
	write_id = write_id < 14 ? write_id + 1 : 0;
	for (unsigned i = 0; i < 20 && ((swr_rd(SWRM_CMD_FIFO_STATUS) >> 8) & 0x1f) >= CODEC_WR_DEPTH; i++) {
		sleep_us(500);
	}
	wr(swr.base + SWRM_CMD_FIFO_WR_CMD, reg | (uint32_t)write_id << 16 | (uint32_t)device << 20 | (uint32_t)value << 24);
	sleep_us(150);
	return true;
}

/* ... and one read: the answer's id is in bits 11:8, its value in 7:0.  False if it does not come, or is not this command's. */
static bool
swr_read(uint8_t device, uint16_t reg, uint8_t *value)
{
	uint32_t command, answer = 0;

	read_id = read_id < 14 ? read_id + 1 : 0;
	command = reg | (uint32_t)read_id << 16 | (uint32_t)device << 20 | 1u << 24;
	for (unsigned i = 0; i < 20 && ((swr_rd(SWRM_CMD_FIFO_STATUS) >> 8) & 0x1f) >= CODEC_WR_DEPTH; i++) {
		sleep_us(500);
	}
	sleep_us(100);
	wr(swr.base + SWRM_CMD_FIFO_RD_CMD, command);
	sleep_us(250);
	for (unsigned tries = 0; tries < 4; tries++) {
		/* the reads come back counted in bits 20:16 */
		for (unsigned i = 0; i < 20 && ((swr_rd(SWRM_CMD_FIFO_STATUS) >> 16) & 0x1f) == 0; i++) {
			sleep_us(500);
		}
		answer = swr_rd(SWRM_CMD_FIFO_RD_FIFO);
		if (((answer >> 8) & 0xf) == read_id) {
			*value = (uint8_t)answer;
			return true;
		}
		sleep_us(500);
	}
	say("SoundWire: device %u register %#x: no answer (the status %#x, the last word %#x)\n", device, reg,
	    swr_rd(SWRM_CMD_FIFO_STATUS), answer);
	return false;
}

/* ... and one read that says nothing when it does not come (codec_regdump()'s): swr_read() apart from its one saying */
static bool
swr_read_quiet(uint8_t device, uint16_t reg, uint8_t *value)
{
	uint32_t command, answer = 0;

	read_id = read_id < 14 ? read_id + 1 : 0;
	command = reg | (uint32_t)read_id << 16 | (uint32_t)device << 20 | 1u << 24;
	for (unsigned i = 0; i < 20 && ((swr_rd(SWRM_CMD_FIFO_STATUS) >> 8) & 0x1f) >= CODEC_WR_DEPTH; i++) {
		sleep_us(500);
	}
	sleep_us(100);
	wr(swr.base + SWRM_CMD_FIFO_RD_CMD, command);
	sleep_us(250);
	for (unsigned tries = 0; tries < 4; tries++) {
			for (unsigned i = 0; i < 20 && ((swr_rd(SWRM_CMD_FIFO_STATUS) >> 16) & 0x1f) == 0; i++) {
				sleep_us(500);
			}
			answer = swr_rd(SWRM_CMD_FIFO_RD_FIFO);
			if (((answer >> 8) & 0xf) == read_id) {
				*value = (uint8_t)answer;
				return true;
			}
			sleep_us(500);
	}
	return false;
}

/* The codec's transmit half, enumerated: its number on the bus, 0 if it did not show up in 200 ms */
static uint8_t
codec_wait(void)
{
	for (unsigned waited = 0; waited < 200; waited++) {
		for (uint8_t d = 1; d <= CODEC_DEVICES; d++) {
			uint64_t id = (uint64_t)swr_rd(SWRM_ENUMERATOR_DEV_ID_2(d)) << 32 | swr_rd(SWRM_ENUMERATOR_DEV_ID_1(d));
			uint32_t status = (swr_rd(SWRM_MCP_SLV_STATUS) >> (2 * d)) & 3;

			if ((id & 0xffffffffffffull) == CODEC_TX_ID && (status == 1 || status == 2)) {
				say("the codec is device %u on the bus (ID %#llx, status %u) after %u ms\n", d, id & 0xffffffffffffull, status, waited);
				return d;
			}
		}
		sleep_ms(1);
	}
	say("the codec did not show up on the bus: the master has seen\n");
	for (uint8_t d = 1; d <= CODEC_DEVICES; d++) {
		uint64_t id = (uint64_t)swr_rd(SWRM_ENUMERATOR_DEV_ID_2(d)) << 32 | swr_rd(SWRM_ENUMERATOR_DEV_ID_1(d));

		if (id != 0) {
			say("  device %u: ID %#llx\n", d, id);
		}
	}
	say("  the devices' status %#x\n", swr_rd(SWRM_MCP_SLV_STATUS));
	return 0;
}

/* Bits of one of the codec's registers put as asked for (read, changed, written): false if it cannot be read */
static bool
codec_bits(uint16_t reg, uint8_t mask, uint8_t value)
{
	uint8_t was;

	if (!swr_read(codec_device, reg, &was)) {
		return false;
	}
	if ((was & mask) == value) {
		return true;
	}
	return swr_write(codec_device, reg, (uint8_t)((was & ~mask) | (value & mask)));
}

/* "MIC BIAS1" on, as the stock software brings it for its DMIC path, and before it what of the codec's own setting up that
 * takes: its fine adjustment, its bias and its reference (the vendor's init_reg), every interrupt masked (none is taken
 * here), and the voltage. */
static bool
bias_put_on(void)
{
	uint8_t code = (uint8_t)((codec_bias_mv - 1000) / 50), micb = 0, micb3 = 0, bias = 0;

	if (!codec_bits(WCD_VBG_FINE_ADJ, 0xff, 0xa5) ||
	    !codec_bits(WCD_INTR_MASK_0, 0xff, 0xff) || !codec_bits(WCD_INTR_MASK_0 + 1, 0xff, 0xff) ||
	    !codec_bits(WCD_INTR_MASK_0 + 2, 0xff, 0xff) ||
	    !codec_bits(WCD_MICB1, 0x3f, code) || !codec_bits(WCD_MICB3, 0x3f, code) ||
	    !codec_bits(WCD_BIAS, 0x80, 0x80) || !codec_bits(WCD_BIAS, 0x40, 0x40)) {
		return false;
	}
	sleep_ms(10);
	if (!codec_bits(WCD_BIAS, 0x40, 0) || !codec_bits(WCD_MICB1_TEST_CTL_1, 0xe0, 0xe0)) {
		return false;
	}

	/* Linux's wcd939x_io_init() -- the codec's own setting up, as its probe has it --, what of it was not made here
	 * (2026-12-12, run 466): the noise filters' resistors of the other three biases (MICB1's is above, the same bits), the clock
	 * scaler of its DMICs, the currents of the transmit front end's second stage, the clock and the reset of its second front end's
	 * headset detection, and its E_CFG0 (idle stereo, the noise cancelling off by itself).  The headphones' part of it (their
	 * RDACs, surge, OCP) is not this tablet's.  Said if one does not take: the microphone does not hang on any one of them */
	static const uint16_t init[][3] = {
		{ WCD_MICB2_TEST_CTL_1, 0xe0, 0xe0 }, { WCD_MICB3_TEST_CTL_1, 0xe0, 0xe0 }, { WCD_MICB4_TEST_CTL_1, 0xe0, 0xe0 },
		{ WCD_CDC_DMIC_CTL, 0x02, 0x02 }, { WCD_TX_FE_ICTRL_STG2CASC_ULP, 0xff, 0x14 }, { WCD_TX_FE_ICTRL_STG2MAIN_ULP, 0x1f, 0x08 },
		{ WCD_TX_3_4_TEST_BLK_EN2, 0x01, 0x00 }, { WCD_E_CFG0, 0xff, 0x05 },
	};

	for (unsigned i = 0; i < sizeof(init) / sizeof(init[0]); i++) {
		uint8_t v = 0;

		(void)codec_bits(init[i][0], (uint8_t)init[i][1], (uint8_t)init[i][2]);
		if (!swr_read(codec_device, init[i][0], &v) || (v & init[i][1]) != init[i][2]) {
			say("the codec's setting up: register %#x reads %#x, not %#x\n", init[i][0], v, init[i][2]);
		}
	}

	/* the clocks the bias's path asks of the codec (TXD3 to TXD0, its analog and its transmit ones) and the four biases' own */
	if (!codec_bits(WCD_CDC_DIG_CLK_CTL, 0xf0, 0xf0) || !codec_bits(WCD_CDC_ANA_CLK_CTL, 0x10, 0x10) ||
	    !codec_bits(WCD_CDC_ANA_TX_CLK_CTL, 0x01, 0x01) || !codec_bits(WCD_MICB1_TEST_CTL_2, 0x01, 0x01) ||
	    !codec_bits(WCD_MICB2_TEST_CTL_2, 0x01, 0x01) || !codec_bits(WCD_MICB3_TEST_CTL_2, 0x01, 0x01) ||
	    !codec_bits(WCD_MICB4_TEST_CTL_2, 0x01, 0x01) || !codec_bits(WCD_MICB1, 0xc0, 0x40) || !codec_bits(WCD_MICB3, 0xc0, 0x40)) {
		return false;
	}
	bias_taken = true;
	sleep_ms(1);
	if (swr_read(codec_device, WCD_MICB1, &micb) && swr_read(codec_device, WCD_MICB3, &micb3) && swr_read(codec_device, WCD_BIAS, &bias)) {
		say("the codec's MIC BIAS1 and MIC BIAS3 are ON at %u mV: MICB1 (%#x) = %#x, MICB3 (%#x) = %#x, the bias (%#x) = %#x\n",
		    codec_bias_mv, WCD_MICB1, micb, WCD_MICB3, micb3, WCD_BIAS, bias);
	} else {
		say("the codec's MIC BIAS1 and MIC BIAS3 are put on (their code %#x, enabled): not read back\n", code);
	}
	return true;
}

/* ---- the codec's analog microphone: its ADC, the bus's port for it, the decimator from the SoundWire input ------------------- */
static bool heard_of(bool done, bool whole_second, bool dead);
static bool graphs_on(void);
static bool graphs_start(void);
static void graphs_stop(void);
static bool listen(bool darwin);
static bool codec_on(void);
static void codec_off(void);

/*
 * The Alldocube U880's microphone is the codec's analog one (AMIC1 into ADC1: the vendor's mixer paths record "handset-mic" from
 * "amic1"; the stock tree's SoundWire DMICs are on no bus of the tablet's).  Its sample goes over the codec's SoundWire port -- the
 * slave's data port 1, channel 1 -- to the master's port 2 channel 1 ("ADC1 ChMap" SWRM_TX2_CH1), which the TX macro knows as its
 * SoundWire input 4, into decimator 2 (TX_CODEC_DMA_TX_3's third channel).  What the codec and the master are told is mic.c's way
 * with the WCD938x (datapath_on(): the banks not in use written, then the switch), and mainline's with the WCD9395; the three do
 * not agree on the frame and the intervals, and whether the slave's data port lives at 0x200 (the specification's DP1, mainline)
 * or at 0x100 (as mic.c wrote the WCD938x's and it was heard) is not known: so a sweep (analog_combos[]).  Mainline's for this
 * tablet, as its bus has it, stands first (2026-12-12, run 457), sun's after it; and the TX macro's SoundWire clock, which no
 * version of this driver had put on, is on from clocks_on().  (Run 363: every command answered, and no read ever came back;
 * run 456, the interface mended and sun's alone: the reads came back, every sample at the negative rail.)
 */
#define WCD_ANA_TX_CH1              0x300e          /* bits 4:0: ADC1's volume, 0 to 20 (the vendor's mixer: 12) */
#define WCD_ANA_TX_CH2              0x300f          /* bit 6: ADC1's filter held at its start */
#define WCD_TX_NEW_CH12_MUX         0x3127          /* bits 2:0: what ADC1 takes: 1 is AMIC1 (the reset's) */
#define WCD_SWR_TX_CLK_RATE         0x3405          /* bits 3:0 (bank 0), 7:4 (bank 1): the bus's clock: 0 is 9.6 MHz */
#define WCD_CDC_TX_ANA_MODE_0_1     0x3410          /* bits 3:0: ADC1's mode: 5 is low power ("TX0 MODE" ADC_LP) */
#define WCD_CDC_REQ_CTL             0x3457          /* bit 1: the request at 4.8 MHz; bit 0: no notch filter */

#define VA_SWR_MIC_CTL0             0x00d0          /* ... _2 at +8: 0xCC, as mainline's VA macro leaves them */
#define SWRS_SCP_CONTROL            0x0044          /* the slave: bit 6 the bank in use */
#define SWRS_SCP_FRAME_CTRL_BANK(m) (0x0060 + 0x10 * (m))
#define SWRS_SCP_HOST_CLK_DIV2_CTL_BANK(m) (0x00e0 + 0x10 * (m))
#define SWRS_DP_CHANNEL_ENABLE_BANK(b, m) ((b) + 0x20 + 0x10 * (m))     /* the slave's data port: b is 0x100 or 0x200 */
#define SWRS_DP_SAMPLE_CONTROL_1_BANK(b, m) ((b) + 0x22 + 0x10 * (m))
#define SWRS_DP_SAMPLE_CONTROL_2_BANK(b, m) ((b) + 0x23 + 0x10 * (m))
#define SWRS_DP_OFFSET_CONTROL_1_BANK(b, m) ((b) + 0x24 + 0x10 * (m))
#define SWRS_DP_OFFSET_CONTROL_2_BANK(b, m) ((b) + 0x25 + 0x10 * (m))
#define SWRS_DP_LANE_CONTROL_BANK(b, m) ((b) + 0x28 + 0x10 * (m))
#define SWRM_MCP_STATUS             0x104c          /* the master: bit 0 the bank in use */
#define SWRM_MCP_FRAME_CTRL_BANK(m)  (0x101c + 0x40 * (m))    /* [7:3] the rows, [2:0] the columns, [19:16] the sync signal's period less one, [8] the clock halved */
#define SWRM_DP_PORT_CTRL_BANK(p, m) (0x1124 + 0x100 * ((p) - 1) + 0x40 * (m))   /* the master's port p (from 1): [2:0] the interval, [15:8] and [23:16] the offsets, [24] the channel's enable */
#define SWRM_DP_PORT_CTRL_2_BANK(p, m) (SWRM_DP_PORT_CTRL_BANK(p, m) + 4)        /* [1:0] the lane */
#define SWRM_DP_BLOCK_CTRL_1_BANK(p, m) (SWRM_DP_PORT_CTRL_BANK(p, m) + 8)       /* [2:0] the block's size less one */
#define SWRM_DP_PORT_HCTRL_BANK(p, m) (SWRM_DP_PORT_CTRL_BANK(p, m) + 0x10)      /* [7:4] hstop, [3:0] hstart */

struct analog_combo {
	uint16_t dp;                /* the slave's data port registers: 0x200 (the specification's DP1) or 0x100 (mic.c's) */
	uint8_t port;               /* the master's port: 2 (the vendor's SWRM_TX2_CH1) or 1 */
	uint8_t slave_interval, master_interval;
	uint8_t ssp;                /* the frame's sync signal period in the master's frame control (0: left as it is) */
	uint8_t input;              /* the TX macro's SoundWire input: 4 for the master's port 2 channel 1, 0 for port 1 channel 1 */
	uint8_t dec;                /* the decimator of the TX macro */
	uint8_t slane;              /* the slave's port's lane: mainline's bus leaves 0; sun's and mic.c wrote 1 or 2 */
	uint8_t mlane;              /* the master's port's lane: 2 for its port 2 (the stock tree's ports-lane-control), 1 for its port 1 */
	uint8_t rate;               /* the codec's SoundWire transmit clock: 0 is 9.6 MHz, 1 is 4.8 MHz (its ADC in low power) */
	uint8_t flags;              /* 1: the devices' clock not halved (mainline's way; mic.c halves it); 2: the slave's frame control not
	                             * written (mainline's way too: nothing of the bus is written to the codec) */
};
static const struct analog_combo analog_combos[] = {
	{ 0x100, 2, 0, 1, 0, 0, 0, 0, 2, 1, 3 },     /* mainline's, as its bus has it on this tablet: the slave's interval 1 (a 0 in its register), its lane 0; the master's 1 and lane 2 (the stock tree's); SWR_MIC0 into decimator 0; the codec at 4.8 MHz, its ADC in low power */
	{ 0x100, 2, 0, 1, 0, 0, 2, 0, 2, 1, 3 },     /* the same into decimator 2, the stock's decimator of AMIC1 */
	{ 0x100, 2, 0, 1, 0, 4, 2, 0, 2, 1, 3 },     /* the same by the stock's name of the input, SWR_MIC4 */
	{ 0x100, 2, 0, 1, 0, 0, 0, 0, 2, 0, 3 },     /* mainline's at 9.6 MHz */
	{ 0x100, 2, 1, 1, 0, 4, 2, 2, 2, 1, 0 },     /* sun's for ADC1 in low power: the interval 1 in both registers, lane 2, the clock halved (run 456: every sample at the negative rail) */
	{ 0x100, 2, 1, 1, 0, 0, 0, 2, 2, 1, 0 },     /* ... on SWR_MIC0 into decimator 0 */
	{ 0x100, 2, 2, 2, 0, 4, 2, 1, 1, 0, 0 },     /* the slave's port at 0x100 as mic.c wrote the WCD938x's: the intervals 2, lane 1 */
	{ 0x100, 2, 3, 7, 6, 4, 2, 1, 1, 0, 0 },     /* mic.c's intervals and period */
	{ 0x100, 1, 3, 7, 6, 0, 0, 1, 1, 0, 0 },     /* the master's port 1 channel 1 */
	{ 0x200, 2, 1, 1, 6, 4, 2, 1, 1, 0, 0 },     /* the slave's port at 0x200 (the specification's DP1) with the interval 1 and mic.c's period */
	{ 0x100, 2, 4, 4, 6, 4, 2, 1, 1, 0, 0 },     /* the intervals 4 and 4 */
};
static unsigned mic_analog, mic_combo;          /* boot-args mic_analog=1 (the sweep), mic_combo=N (that one alone); 0, of itself: all of them */
/*
 * What Darwin's path is made by where the board's microphone is the codec's analog one (mic { } analog; mic=4): the one
 * combination of the sweep run 457 heard -- sun's numbers for the bus, the TX macro's input 0 (SWR_MIC0, mainline's for
 * this tablet) into decimator 0.  Until run 458 mic=4 put the DMIC's decimator on here, which this board has no microphone
 * behind.
 */
static const struct analog_combo darwin_analog = { 0x100, 2, 1, 1, 0, 0, 0, 2, 2, 1, 0 };
static bool analog_up, dec_swr_up;

/* A command to all the devices on the bus (device 15, command id 15), and the 10 ms the vendor leaves after it */
static void
swr_broadcast(uint16_t reg, uint8_t value)
{
	wr(swr.base + SWRM_CMD_FIFO_WR_CMD, reg | 0xfu << 16 | 0xfu << 20 | (uint32_t)value << 24);
	sleep_ms(10);
}

/* One bank of the bus's data path for ADC1: the slave's port and the master's, as mic.c's port_config() writes them */
static bool
analog_port(const struct analog_combo *c, uint8_t bank, bool first)
{
	if (first) {
		/* the devices' clock halved in that bank, to all of them (mic.c's way with the WCD938x; mainline's bus writes nothing of
		 * the kind: put back for a combination that says so, whatever the one before left) */
		swr_broadcast(SWRS_SCP_HOST_CLK_DIV2_CTL_BANK(bank), (c->flags & 1u) ? 0x00 : 0x01);
	}
	if (!swr_write(codec_device, SWRS_DP_CHANNEL_ENABLE_BANK(c->dp, bank), 0x01) ||
	    !swr_write(codec_device, SWRS_DP_SAMPLE_CONTROL_1_BANK(c->dp, bank), c->slave_interval) ||
	    !swr_write(codec_device, SWRS_DP_SAMPLE_CONTROL_2_BANK(c->dp, bank), 0) ||
	    !swr_write(codec_device, SWRS_DP_OFFSET_CONTROL_1_BANK(c->dp, bank), 0) ||
	    !swr_write(codec_device, SWRS_DP_OFFSET_CONTROL_2_BANK(c->dp, bank), 0) ||
	    !swr_write(codec_device, SWRS_DP_LANE_CONTROL_BANK(c->dp, bank), c->slane)) {
		return false;
	}
	swr_put(SWRM_DP_PORT_CTRL_BANK(c->port, bank), 1u << 24 | (uint32_t)c->master_interval);
	swr_put(SWRM_DP_PORT_CTRL_2_BANK(c->port, bank), c->mlane);
	swr_put(SWRM_DP_BLOCK_CTRL_1_BANK(c->port, bank), 0);
	swr_put(SWRM_DP_PORT_HCTRL_BANK(c->port, bank), 0xf0);
	return true;
}

/* The bus and the codec's port as a recording has them: the codec's clock rate in the bank to come, both banks' ports, the frame
 * (50 rows and 16 columns: the clock at 9.6 MHz, the period the combination says), the switch.  False where a write is not
 * answered. */
static bool
analog_datapath(const struct analog_combo *c)
{
	uint8_t current = 0, bank;
	uint32_t frame;

	if (!swr_read(codec_device, SWRS_SCP_CONTROL, &current)) {
		return false;
	}
	bank = (current & 0x40) ? 0 : 1;
	if (!codec_bits(WCD_SWR_TX_CLK_RATE, bank ? 0xf0 : 0x0f, bank ? (uint8_t)(c->rate << 4) : c->rate) ||
	    !codec_bits(WCD_TX_NEW_CH12_MUX, 0x07, 1)) {
		return false;
	}
	bank = (swr_rd(SWRM_MCP_STATUS) & 1) ? 0 : 1;
	if (!analog_port(c, bank, true)) {
		return false;
	}
	frame = (swr_rd(SWRM_MCP_FRAME_CTRL_BANK(bank)) & ~0xff07ffu) | 1u << 3 | 7u;
	if (c->ssp != 0) {
		frame |= (uint32_t)(c->ssp - 1) << 16;
	}
	swr_put(SWRM_MCP_FRAME_CTRL_BANK(bank), frame);
	if ((c->flags & 2u) == 0) {
		swr_broadcast(SWRS_SCP_FRAME_CTRL_BANK(bank), 1u << 3 | 7u);
	}
	sleep_ms(2);
	if ((swr_rd(SWRM_MCP_STATUS) & 1) != bank) {
		say("the analog path: the banks did not switch (the master is in bank %u, asked for %u)\n", swr_rd(SWRM_MCP_STATUS) & 1, bank);
		return false;
	}
	if (!analog_port(c, bank ? 0 : 1, false) || !codec_bits(WCD_SWR_TX_CLK_RATE, bank ? 0x0f : 0xf0, bank ? c->rate : (uint8_t)(c->rate << 4))) {
		return false;
	}
	{
		uint8_t v[4] = { 0 };

		(void)swr_read(codec_device, SWRS_DP_CHANNEL_ENABLE_BANK(c->dp, bank), &v[0]);
		(void)swr_read(codec_device, SWRS_DP_SAMPLE_CONTROL_1_BANK(c->dp, bank), &v[1]);
		(void)swr_read(codec_device, SWRS_DP_LANE_CONTROL_BANK(c->dp, bank), &v[2]);
		(void)swr_read(codec_device, SWRS_SCP_FRAME_CTRL_BANK(bank), &v[3]);
		say("the analog path: bank %u, the slave's port at %#x: channels %#x, interval %u, lane %u, its frame %#x; the master's port %u: "
		    "%#x, lane %#x; the frame %#x\n", bank, c->dp, v[0], v[1], v[2], v[3], c->port, swr_rd(SWRM_DP_PORT_CTRL_BANK(c->port, bank)),
		    swr_rd(SWRM_DP_PORT_CTRL_2_BANK(c->port, bank)), swr_rd(SWRM_MCP_FRAME_CTRL_BANK(bank)));
	}
	return true;
}

/* ADC1 on, in low power mode, as mic.c's adc1_on() has it and the vendor's mixer paths ("TX0 MODE" ADC_LP, "ADC1 Volume" 12) */
static bool
analog_adc_on(void)
{
	return codec_bits(WCD_ANA_TX_CH1, 0x1f, 12) && codec_bits(WCD_CDC_ANA_CLK_CTL, 0x08, 0x08) &&
	       codec_bits(WCD_CDC_REQ_CTL, 0x02, 0x02) && codec_bits(WCD_CDC_REQ_CTL, 0x01, 0x00) &&
	       codec_bits(WCD_ANA_TX_CH2, 0x40, 0x40) && codec_bits(WCD_CDC_TX_ANA_MODE_0_1, 0x0f, 5) &&
	       codec_bits(WCD_CDC_DIG_CLK_CTL, 0x10, 0x10) && codec_bits(WCD_ANA_TX_CH2, 0x40, 0x00);
}

/* The decimator's filter, its corner as the path was set, with the change given its stroke as Linux gives it (its
 * tx_macro_tx_hpf_delay() for a codec's microphone: the corner's field alone, the gate open for the stroke, closed on the direct
 * again).  Until run 466 the register was written whole where the path comes up -- the corner at 150 Hz and never back, its
 * other bits cleared --, and Linux writes the one field and leaves the rest at the reset (bit 4 set). */
static void
dec_corner_back(const char *when)
{
	const unsigned d = mic_dec;

	wr(tx.base + TX_PATH_CFG(d), (rd(tx.base + TX_PATH_CFG(d)) & ~(3u << 5)) | corner_set);
	wr(tx.base + TX_PATH_HPF(d), 2);
	OSMemoryBarrier();
	sleep_ms(1);
	wr(tx.base + TX_PATH_HPF(d), 1);
	say("the decimator %u's filter: its corner back at %#x, %s; the register %#x, the gate %#x\n", d, corner_set, when,
	    rd(tx.base + TX_PATH_CFG(d)), rd(tx.base + TX_PATH_HPF(d)));
}

/* The decimator from the SoundWire's input INPUT, as tx_macro_enable_dec() has it for a codec's microphone: the input, the
 * path's clock, muted, the filter settled, then unmuted after 100 ms, its corner back after 300 ms */
static void
dec_swr_on(uint8_t input)
{
	const unsigned d = mic_dec;

	wr(tx.base + TX_DEC_MUX_CFG1(d), 1);                                     /* the SoundWire's input, not a DMIC's */
	wr(tx.base + TX_DEC_MUX_CFG0(d), (rd(tx.base + TX_DEC_MUX_CFG0(d)) & ~0xffu) | (input + 1));
	/* the filter at 150 Hz while the path settles; its corner as the path was set comes back 300 ms on (dec_corner_back()).  The
	 * rest of the register as it is, as Linux writes that field alone; bit 7 cleared: no DMIC (the SoundWire's input) */
	corner_set = rd(tx.base + TX_PATH_CFG(d)) & (3u << 5);
	corner_periods = 0;
	corner_back = corner_set != (2u << 5);
	wr(tx.base + TX_PATH_CFG(d), (rd(tx.base + TX_PATH_CFG(d)) & ~0xe0u) | (2u << 5));
	wr(tx.base + TX_PATH_CTL(d), (1u << 5) | (1u << 4) | 4u);                 /* the clock on, muted, 48 kHz */
	wr(tx.base + TX_PATH_HPF(d), 0);
	OSMemoryBarrier();
	sleep_ms(1);
	wr(tx.base + TX_PATH_HPF(d), 2);
	sleep_ms(1);
	wr(tx.base + TX_PATH_HPF(d), 0);
	wr(tx.base + TX_PATH_HPF(d), 1);
	sleep_ms(6);
	wr(tx.base + TX_PATH_GAIN(d), 0);                                        /* 0 dB */
	dec_swr_up = true;
	sleep_ms(100);
	wr(tx.base + TX_PATH_CTL(d), rd(tx.base + TX_PATH_CTL(d)) & ~(1u << 4));
	say("the decimator %u from the SoundWire's input %u: mux %#x %#x, path %#x %#x %#x %#x, the TX macro's SoundWire clock %#x\n", d, input,
	    rd(tx.base + TX_DEC_MUX_CFG0(d)), rd(tx.base + TX_DEC_MUX_CFG1(d)), rd(tx.base + TX_PATH_CTL(d)),
	    rd(tx.base + TX_PATH_CFG(d)), rd(tx.base + TX_PATH_GAIN(d)), rd(tx.base + TX_PATH_HPF(d)), rd(tx.base + TX_SWR_CONTROL));
}

static void
dec_swr_off(void)
{
	if (!dec_swr_up) {
		return;
	}
	dec_swr_up = false;
	wr(tx.base + TX_PATH_CTL(mic_dec), rd(tx.base + TX_PATH_CTL(mic_dec)) | (1u << 4));
	if (corner_back) {
		dec_corner_back("as the path goes, the 300 ms not reached");
	}
	wr(tx.base + TX_PATH_CTL(mic_dec), rd(tx.base + TX_PATH_CTL(mic_dec)) & ~(1u << 5));
}

/* All of it for one combination: the VA macro's SoundWire inputs, the bus, ADC1, the decimator.  False where it stops */
static bool
analog_on(const struct analog_combo *c)
{
	unsigned i;

	for (i = 0; i < 3; i++) {
		wr(va.base + VA_SWR_MIC_CTL0 + 4 * i, 0xcc);
	}
	mic_dec = c->dec;
	if (!analog_datapath(c) || !analog_adc_on()) {
		return false;
	}
	dec_swr_on(c->input);
	analog_up = true;
	return true;
}

/* ADC1 and its request off again (the bus and the codec stay up: a sweep holds them) */
static void
analog_off(void)
{
	dec_swr_off();
	if (analog_up) {
		(void)codec_bits(WCD_CDC_TX_ANA_MODE_0_1, 0x0f, 0);
		(void)codec_bits(WCD_CDC_DIG_CLK_CTL, 0x10, 0);
		(void)codec_bits(WCD_CDC_REQ_CTL, 0x02, 0);
		(void)codec_bits(WCD_CDC_ANA_CLK_CTL, 0x08, 0);
		/* (run 363: these four reads were of the bare offsets -- address 0x1224 -- and the kernel aborted: swr_rd() they meant) */
		swr_put(SWRM_DP_PORT_CTRL_BANK(2, 0), swr_rd(SWRM_DP_PORT_CTRL_BANK(2, 0)) & ~(1u << 24));
		swr_put(SWRM_DP_PORT_CTRL_BANK(2, 1), swr_rd(SWRM_DP_PORT_CTRL_BANK(2, 1)) & ~(1u << 24));
		swr_put(SWRM_DP_PORT_CTRL_BANK(1, 0), swr_rd(SWRM_DP_PORT_CTRL_BANK(1, 0)) & ~(1u << 24));
		swr_put(SWRM_DP_PORT_CTRL_BANK(1, 1), swr_rd(SWRM_DP_PORT_CTRL_BANK(1, 1)) & ~(1u << 24));
		(void)swr_write(codec_device, SWRS_DP_CHANNEL_ENABLE_BANK(0x200, 0), 0);
		(void)swr_write(codec_device, SWRS_DP_CHANNEL_ENABLE_BANK(0x200, 1), 0);
		(void)swr_write(codec_device, SWRS_DP_CHANNEL_ENABLE_BANK(0x100, 0), 0);
		(void)swr_write(codec_device, SWRS_DP_CHANNEL_ENABLE_BANK(0x100, 1), 0);
		analog_up = false;
	}
}

/*
 * mic=3 mic_analog=1: the analog combinations one after the other, the codec and the bus held up across them, each listened to for
 * mic_sweep_secs seconds and said of as the DMICs' sweep is.  mic_combo=N: that one of them, alone.
 */
static void
analog_sweep(void)
{
	const unsigned count = sizeof(analog_combos) / sizeof(analog_combos[0]);
	unsigned first = mic_combo >= 1 && mic_combo <= count ? mic_combo - 1 : 0, last = mic_combo >= 1 && mic_combo <= count ? first + 1 : count;
	unsigned alive = 0;

	codec_held = true;
	mic_secs = mic_sweep_secs;
	if (!prm_all() || !blocks_from_board() || !(clocks_on(), codec_on())) {
		codec_held = false;
		codec_off();
		clocks_off();
		broken = true;
		say("the analog sweep: the codec did not come up on the bus\n");
		return;
	}
	for (unsigned i = first; i < last && !stopping; i++) {
		const struct analog_combo *c = &analog_combos[i];
		bool done, heard;

		broken = false;
		say("analog sweep %u: the slave's port at %#x (lane %u), the master's port %u (lane %u), the intervals %u and %u, the frame's period %u, the SoundWire's input %u into decimator %u; the codec's clock %s; %s%s\n",
		    i + 1, c->dp, c->slane, c->port, c->mlane, c->slave_interval, c->master_interval, c->ssp, c->input, c->dec,
		    c->rate ? "4.8 MHz" : "9.6 MHz", (c->flags & 1u) ? "the devices' clock as it is" : "the devices' clock halved",
		    (c->flags & 2u) ? ", the slave's frame control left" : ", the slave's frame control written");
		done = analog_on(c) && graphs_on() && graphs_start() && listen(false) && !broken;
		graphs_stop();
		analog_off();
		heard = heard_of(done, last_second_whole, last_was_dead);
		alive += heard;
		say("analog sweep %u: %s\n", i + 1, !done || broken ? "STOPPED" : !last_second_whole ? "NO WHOLE SECOND CAME" : last_was_dead ?
		    "a dead input" : "SOMETHING IS HEARD");
		sleep_ms(300);
	}
	codec_held = false;
	codec_off();
	clocks_off();
	say("the analog sweep: %u of %u combinations with something heard\n", alive, last - first);
}

/*
 * EXPERIMENT (boot-arg mic_regdump=1): the codec's registers as its reset left them, the four pages of its map (0x30,
 * 0x31, 0x34, 0x35: 256 each), said by rows of sixteen before anything of ours is written to them (2026-12-12, run 458).  To be
 * set, on the host, against mainline's table of them (wcd939x-sdw.c: wcd939x_defaults[], which its bus writes to the codec
 * as it attaches) and against its io_init: a register that differs is one no version of this driver has written.  A read that is
 * not answered is counted, not said.
 */
static void
codec_regdump(void)
{
	static const uint16_t pages[] = { 0x3000, 0x3100, 0x3400, 0x3500 };
	unsigned missing = 0;

	for (unsigned p = 0; p < sizeof(pages) / sizeof(pages[0]); p++) {
		for (uint32_t base = pages[p]; base < (uint32_t)pages[p] + 0x100u; base += 16) {
			uint8_t v[16];
			char line[64];
			unsigned at = 0;

			for (unsigned i = 0; i < 16; i++) {
				v[i] = 0;
				if (!swr_read_quiet(codec_device, (uint16_t)(base + i), &v[i])) {
					missing++;
				}
				at += (unsigned)snprintf(line + at, sizeof(line) - at, " %02x", v[i]);
			}
			say("the codec's registers %04x:%s\n", base, line);
		}
	}
	say("the codec's registers: said (%u of 1024 reads not answered)\n", missing);
}

/*
 * EXPERIMENT (boot-arg mic_regdump=2): the path's registers as it runs, read once after the first second of Darwin's
 * recording (2026-12-12, run 464): rows of the codec -- its biases and transmit channels, its transmit digital pages, its
 * SoundWire control and its port 1 in both banks --, the master's frame and its ports 1 and 2 in both banks, and the TX
 * macro's clocks and decimator 0.
 */
static void
path_row(uint32_t base)
{
	char line[96];
	unsigned at = 0;

	for (uint32_t i = 0; i < 16; i++) {
		uint8_t v = 0;

		(void)swr_read_quiet(codec_device, (uint16_t)(base + i), &v);
		at += (unsigned)snprintf(line + at, sizeof(line) - at, " %02x", v);
	}
	say("the path: codec %04x:%s\n", base, line);
}

static void
path_dump(void)
{
	static const uint16_t rows[] = { 0x3000, 0x3010, 0x3020, 0x3060, 0x3070, 0x3120, 0x3400, 0x3410, 0x3450, 0x3460,
		0x0040, 0x0060, 0x0100, 0x0110, 0x0120, 0x0130, 0x3080, 0x31d0, 0x31e0, 0x3580 };

	for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		path_row(rows[i]);
	}
	say("the path: the master: frame bank 0 %#x, bank 1 %#x; the devices' status %#x; the link %#x\n",
			    swr_rd(SWRM_MCP_FRAME_CTRL_BANK(0)), swr_rd(SWRM_MCP_FRAME_CTRL_BANK(1)), swr_rd(SWRM_MCP_SLV_STATUS),
			    swr_rd(SWRM_LINK_STATUS));
	say("the path: the master: port 2 bank 0 %#x %#x %#x, bank 1 %#x %#x %#x; port 1 bank 0 %#x, bank 1 %#x\n",
			    swr_rd(SWRM_DP_PORT_CTRL_BANK(2, 0)), swr_rd(SWRM_DP_PORT_CTRL_2_BANK(2, 0)), swr_rd(SWRM_DP_BLOCK_CTRL_1_BANK(2, 0)),
			    swr_rd(SWRM_DP_PORT_CTRL_BANK(2, 1)), swr_rd(SWRM_DP_PORT_CTRL_2_BANK(2, 1)), swr_rd(SWRM_DP_BLOCK_CTRL_1_BANK(2, 1)),
			    swr_rd(SWRM_DP_PORT_CTRL_BANK(1, 0)), swr_rd(SWRM_DP_PORT_CTRL_BANK(1, 1)));
	say("the path: the TX macro: %#x %#x %#x %#x %#x %#x %#x %#x %#x; %#x %#x %#x %#x\n",
			    rd(tx.base + 0x0000), rd(tx.base + 0x0004), rd(tx.base + TX_SWR_CONTROL), rd(tx.base + 0x000c),
			    rd(tx.base + 0x0010), rd(tx.base + 0x0014), rd(tx.base + 0x0018), rd(tx.base + TX_FS_BROADCAST),
			    rd(tx.base + TX_FREQ_MCLK), rd(tx.base + TX_SWR_AMIC_CTL(0)), rd(tx.base + TX_SWR_AMIC_CTL(1)),
			    rd(tx.base + TX_DEC_MUX_CFG0(0)), rd(tx.base + TX_DEC_MUX_CFG1(0)));
	say("the path: the TX macro: decimator 0: %#x %#x %#x %#x %#x %#x %#x %#x %#x\n",
			    rd(tx.base + TX_PATH_CTL(0)), rd(tx.base + TX_PATH_CFG(0)), rd(tx.base + 0x0408), rd(tx.base + TX_PATH_GAIN(0)),
			    rd(tx.base + TX_PATH_HPF(0)), rd(tx.base + 0x041c), rd(tx.base + TX_PATH_SEC7(0)), rd(tx.base + 0x0430));
}

/* The codec up: said of each step as it is taken; false where it fails, with what was taken left to codec_off() */
static bool
codec_on(void)
{
	uint8_t chip = 0;

	if (!codec_blocks()) {
		return false;
	}
	say("the codec: %u supplies, the reset pin %u, the bus's %u pins, the master at %#x\n", hakios_board()->microphones.codec_supply_count,
	    hakios_board()->mic.codec_reset, hakios_board()->lpass.swr_tx_pin_count, hakios_board()->lpass.va_swr);
	if (!rails(true)) {
		return false;
	}
	codec_reset(false);
	sleep_us(80);
	codec_reset(true);
	reset_released = true;
	sleep_us(80);
	cpu_kept_awake(true);
	if (!island_voted && !lpr_taken) {
		/* (the pins answered "not at all" where no vote for the subsystem's core stood: a data abort, not a reading) */
		say("the subsystem's own pins are NOT touched: the resource manager gave no vote for the subsystem's core\n");
		return false;
	}
	(void)bus_pins(true);
	/* (the microphones' own pads: the board's DMICs'.  Where its microphone is the codec's analog one there are none, and the
	 * pads this driver would mux are the speakers' interface's and the codec's reset on the Alldocube U880: not touched.) */
	if (hakios_board()->microphones.analog == 0) {
		(void)dmic_pins(true);              /* (run 362: the guard was the other way round, and the pads were muxed: the codec's
		                                      * reset among them, driven low: the codec was not on the bus) */
	}
	if (!master_on()) {
		return false;
	}
	master_taken = true;
	codec_device = codec_wait();
	if (codec_device == 0) {
		return false;
	}
	/* on its coming on the bus: its interrupt statuses cleared, its interrupts masked but one (the vendor's way) */
	(void)swr_read(codec_device, WCD_SCP_INTR_STATUS_CLEAR, &chip);
	(void)swr_write(codec_device, WCD_SCP_INTR_STATUS_CLEAR, 0xff);
	(void)swr_write(codec_device, WCD_SCP_INTR_MASK, 0x04);
	chip = 0;
	(void)swr_read(codec_device, WCD_CHIP_ID1, &chip);
	say("the codec's CHIP_ID1 (%#x) = %#x\n", WCD_CHIP_ID1, chip);
	if (mic_regdump) {
		codec_regdump();
	}
	if (!bias_put_on()) {
		return false;
	}
	codec_up = true;
	return true;
}

/* All of it undone, the last first: the bias off, the master off, the pins as they were found, the codec in reset, the
 * supplies let go */
static void
codec_off(void)
{
	codec_up = false;
	if (bias_taken) {
		uint8_t micb = 0;

		(void)codec_bits(WCD_MICB1, 0xc0, 0);
		(void)codec_bits(WCD_MICB3, 0xc0, 0);
		bias_taken = false;
		if (swr_read(codec_device, WCD_MICB1, &micb)) {
			say("the codec's MIC BIAS1 and MIC BIAS3 are off (MICB1 = %#x)\n", micb);
		}
	}
	if (master_taken) {
		master_taken = false;
		master_off();
	}
	dmic_pins(false);
	(void)bus_pins(false);
	cpu_kept_awake(false);
	if (reset_released) {
		reset_released = false;
		codec_reset(false);
		codec_reset_pin_back();
	}
	codec_device = 0;
	if (rails_voted) {
		(void)rails(false);
	}
}

/* ---- up and down ---------------------------------------------------------------------------------------------------- */

static void
undo(void)
{
	graphs_stop();
	analog_off();                            /* (the decimator from the bus, and the analog path where it is up) */
	if ((level >= 3 || mic_codec) && !codec_held) {
		codec_off();                           /* (held: up across a sweep's combinations, undone when the sweep is over) */
	}
	dec_off();
	clocks_off();
	if (memory_taken) {
		hakios_audio_dsp_memory_put();
		memory_taken = false;
	}
}

/* Everything up to the reads, in a recording's order; false if any of it fails. */
static bool
path_up(void)
{
	if (!prm_all()) {
		say("the resource manager's votes were not all given: the macros are not touched\n");
		return false;
	}
	if (!blocks_from_board()) {
		return false;
	}
	if (level == 1) {
		sleep_ms(10);
		look();
		if (mic_codec) {
			/* (mic_codec=1: the codec brought up on the bus -- its clocks, its supplies, its reset, the bus's pins, the master, its
			 * identity, its bias --, the registers looked at once more with the bus up, and all of it undone by undo(): nothing is
			 * listened to.  The Alldocube U880's first step, 2026-12-10.) */
			clocks_on();
			if (codec_on()) {
				look();
			} else {
				say("the codec did not come up on the bus: the looks with it up are not made\n");
			}
		}
		return true;
	}
	clocks_on();
	if (level >= 3 && !codec_up && !codec_on()) {
		return false;                           /* (the codec's bias first: the stock software has it so before its DMIC path) */
	}
	if (hakios_board()->microphones.analog != 0 && level >= 3) {
		/* the codec's analog microphone: by the combination run 457 heard (darwin_analog) */
		if (!analog_on(&darwin_analog)) {
			return false;
		}
	} else {
		dec_on();
	}
	if (mic_probe != 0) {
		pad_probe();
	}
	if (!graphs_on() || !graphs_start()) {
		return false;
	}
	return true;
}

/* What is listened to, as the board says of its microphones: the bottom one's DMIC into its decimator, out of the codec DMA
 * interface the stock software records through. */
static void
microphones_from_board(void)
{
	const struct hakios_board *board = hakios_board();

	mic_dmic = board->microphones.bottom;
	mic_dec = board->microphones.dec;
	mic_lpaif = board->microphones.lpaif;
	mic_intf = board->microphones.intf;
	if (board->microphones.bias_mv != 0) {
		codec_bias_mv = board->microphones.bias_mv;   /* the stock's voltage of the bias (the Alldocube U880's 1800; of itself 2700) */
	}
	mic_mux = mic_dmic + 1;                      /* the decimator's mux numbers its DMICs from one */
}

/*
 * mic_sweep=1: what is listened to, tried one after the other -- the stock software's way first --, each for
 * mic_sweep_secs seconds and said of: which DMIC into which decimator of the TX macro, the clock's divider, the frame
 * counters' way (mic_v41).  Only the combinations that leave the decimator's DMIC mux in its own field.
 */
struct mic_combo {
	uint8_t dmic, dec, div, v41;
};
static const struct mic_combo mic_combos[] = {
	{ 2, 2, 5, 1 },          /* the stock software's bottom microphone and its decimator; the K90's clock */
	{ 0, 2, 5, 1 },          /* the back microphone (the stock's speaker-mic) into the same decimator */
	{ 2, 2, 0, 0 },          /* ... as the stock software has the clock: its divider, the frame counters plain */
	{ 0, 2, 0, 0 },
	{ 2, 0, 5, 1 }, { 2, 1, 5, 1 },
	{ 0, 0, 5, 1 }, { 0, 1, 5, 1 },
	{ 1, 2, 5, 1 }, { 3, 2, 5, 1 },   /* the other DMICs of the two pairs the phone's tree has pins for */
	{ 4, 2, 5, 1 }, { 4, 2, 0, 0 },   /* EXPERIMENT: DMIC4, of the third pair (gpio12 and gpio13) */
};

/* What the sweep counts as heard: the combination's path up and its listen over, a whole second come, and that second not
 * dead.  A listen that got no whole second decides nothing: (on the OnePlus 13, 2026-11-26, a sweep said "SOMETHING IS HEARD"
 * of three combinations that had brought 49 of the 50 periods of their second, not one sample of them looked at.) */
static bool
heard_of(bool done, bool whole_second, bool dead)
{
	return done && whole_second && !dead;
}

static void
sweep(void)
{
	unsigned alive = 0;
	bool up = false;

	if (level >= 3) {
		/* the codec's bias up once, for every combination (its supplies, its reset and its bus are none of the sweep's); the
		 * clocks stay up across them for it */
		codec_held = true;
		if (prm_all() && blocks_from_board()) {
			clocks_on();
			up = codec_on();
		}
		if (!up) {
			codec_held = false;
			codec_off();
			clocks_off();
			broken = true;
			return;
		}
	}
	for (unsigned i = 0; i < sizeof(mic_combos) / sizeof(mic_combos[0]) && !stopping; i++) {
		const struct mic_combo *c = &mic_combos[i];
		bool done, heard;

		microphones_from_board();
		mic_dmic = c->dmic;
		mic_mux = mic_dmic + 1;
		mic_dec = c->dec;
		mic_div = c->div;
		mic_v41 = c->v41;
		broken = false;
		say("sweep %u: DMIC %u into decimator %u, the clock's divider %u, the frame counters %s\n", i + 1, mic_dmic, mic_dec, mic_div,
		    mic_v41 ? "as the codec v4.1 has them" : "plain");
		done = path_up() && listen(false) && !broken;
		undo();
		heard = heard_of(done, last_second_whole, last_was_dead);
		alive += heard;
		say("sweep %u: %s\n", i + 1, !done || broken ? "STOPPED" : !last_second_whole ? "NO WHOLE SECOND CAME" : last_was_dead ?
		    "a dead input" : "SOMETHING IS HEARD");
		sleep_ms(200);
	}
	codec_held = false;
	if (level >= 3) {
		codec_off();
	}
	clocks_off();
	say("the sweep: %u of %u combinations with something heard\n", alive, (unsigned)(sizeof(mic_combos) / sizeof(mic_combos[0])));
}

/*
 * mic=4: the path up whenever Darwin opens /dev/hakios-mic, down when it closes it; after three recordings that broke
 * off, no more until the run ends.
 */
static void hakios_mic_mark(unsigned step);

static void
for_darwin(void)
{
	int major = cdevsw_add(-1, &mic_cdevsw);
	unsigned recordings = 0, failures = 0;

	ring = kalloc_data(RING_FRAMES * sizeof(int16_t), Z_WAITOK | Z_ZERO);
	if (ring == NULL || major < 0 ||
	    devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-mic") == NULL) {
		say("/dev/hakios-mic cannot be made\n");
		return;
	}
	say("THE MICROPHONE IS DARWIN'S (/dev/hakios-mic) from here on, until the run ends: it listens only while Darwin records\n");
	/* the codec, its bus, its clocks and its supplies stay up for the run (2026-12-12, run 459): taken down as a sweep's end
	 * takes them down and brought up again, the codec did not come back (run 458, the second recording: 956 of 1024 reads not
	 * answered) -- Linux takes it from reset once, and starts and ends a stream about its ADC and its ports */
	codec_held = true;               /* for Darwin's recordings; let go when the last is over */
	while (!stopping) {
		bool failed;
		uint64_t began, ns;

		if (!darwin_wants) {
			sleep_ms(20);
			continue;
		}
		lck_mtx_lock(&mic_lock);
		if (stopping) {
			lck_mtx_unlock(&mic_lock);
			break;
		}
		hakios_mic_mark(0xd1);                  /* (the black box: the path is brought up for a recording) */
		recordings++;
		ring_primed = false;
		ring_skipped = ring_dry = 0;
		ring_read = __atomic_load_n(&ring_written, __ATOMIC_ACQUIRE);
		began = mach_absolute_time();
		say("Darwin records (%u): the path up\n", recordings);
		failed = !path_up() || !listen(true) || broken;
		hakios_mic_mark(0xd2);                  /* (the black box: the listening is over; the stream is being undone) */
		absolutetime_to_nanoseconds(mach_absolute_time() - began, &ns);
		say("Darwin's recording %u %s after %llu.%llu s; %llu frames skipped as too late, %llu reads found too little\n", recordings,
		    failed ? "BROKE OFF" : "ended", ns / NSEC_PER_SEC, ns % NSEC_PER_SEC / (NSEC_PER_SEC / 10), ring_skipped, ring_dry);
		undo();
		hakios_mic_mark(0xd4);                  /* (the black box: the stream is undone; the lock is let go) */
		lck_mtx_unlock(&mic_lock);
		if (failed) {
			broken = false;
			if (++failures >= 3) {
				say("three recordings broke off: the microphone stays off until the run ends\n");
				break;
			}
		}
	}
	/*
	 * (2026-12-13) Under the lock, as the way back's own undoing of this path is: the two ran beside each other -- this one
	 * once hakios_mic_reach_dsp_down() had let the lock go --, and the way back's undoes the codec's too since run 588.
	 */
	lck_mtx_lock(&mic_lock);
	codec_held = false;
	hakios_mic_mark(0xd5);                  /* (the black box: the codec, the bus, the clocks and the supplies are being undone) */
	undo();               /* (the codec, the bus, the clocks, the supplies: all of it) */
	hakios_mic_mark(0xd6);                  /* (the black box: all is undone; the thread ends) */
	lck_mtx_unlock(&mic_lock);
}

extern void hakios_blackbox_mark(unsigned where, unsigned step);

/* (2026-12-13) This thread's turns in the black box (0xD1 to 0xD6), for a way back that hung in its seventh step: adsp.c's
 * marks 71 to 79 and 0xA1 to 0xBC there. */
static void
hakios_mic_mark(unsigned step)
{
	hakios_blackbox_mark(0, step);
}

static void
mic_thread(__unused void *parameter, __unused wait_result_t result)
{
	thread_set_thread_name(current_thread(), "mic-reach");
	say("level %u: %s\n", level, level == 1 ? "a look, after the resource manager's votes; nothing written to the macros" :
	    level == 2 ? "the microphone listened to; then all undone" : level == 3 ?
	    "the codec's microphone bias put on, the microphone listened to; then all undone" :
	    "the microphone for Darwin (/dev/hakios-mic), up while Darwin records");
	if (level == 4) {
		for_darwin();
	} else {
		lck_mtx_lock(&mic_lock);
		if (stopping) {
			say("the run has ended: nothing brought up\n");
		} else {
			bool done;

			if (level >= 3 && mic_analog) {          /* (the codec's analog microphone: its combinations) */
				analog_sweep();
				done = !broken;
			} else if (level >= 2 && mic_sweep) {   /* (mic=2, mic=3: what is swept is the DMICs' side) */
				mic_secs = mic_sweep_secs;
				sweep();
				done = !broken;
		} else {
			done = path_up() && (level < 2 || listen(false));
		}

			say("%s; reads %u, errors %u\n", !done || broken ? "STOPPED" : level >= 2 ? "listened" : "done", reads_done, read_errors);
		}
		undo();
		lck_mtx_unlock(&mic_lock);
	}
	running = false;
	say("done\n");
	thread_terminate(current_thread());
}

void
hakios_mic_reach_dsp_up(void)
{
	thread_t thread;

	if (!PE_parse_boot_argn("mic", &level, sizeof(level)) || level == 0) {
		return;
	}
	if (!hakios_board_has(HAKIOS_HAS_MIC_WCD939X)) {
		/* the microphones' wiring below is one phone's */
		say("disabled: this board's board.dts lists no \"mic-wcd939x\"\n");
		level = 0;
		return;
	}
	if (!hakios_adsp_audio_reach()) {
		/* what is sent to the DSP below is AudioReach's */
		say("disabled: this DSP's audio services are not AudioReach's (adsp { } audio = \"apm\")\n");
		level = 0;
		return;
	}
	microphones_from_board();
	/* mic_secs=N: the microphone listened to for N seconds (mic=2; default 10, at most 600)
 * mic_sweep=1: with mic=2, the combinations of mic_combos[] one after the other, each for mic_sweep_secs seconds (default 2) */
	PE_parse_boot_argn("mic_secs", &mic_secs, sizeof(mic_secs));
	(void)PE_parse_boot_argn("mic_bias_mv", &codec_bias_mv, sizeof(codec_bias_mv));   /* EXPERIMENT */
	(void)PE_parse_boot_argn("mic_probe", &mic_probe, sizeof(mic_probe));              /* EXPERIMENT */
	(void)PE_parse_boot_argn("mic_codec", &mic_codec, sizeof(mic_codec));              /* EXPERIMENT: with mic=1, the codec up, nothing listened */
	(void)PE_parse_boot_argn("mic_regdump", &mic_regdump, sizeof(mic_regdump));        /* EXPERIMENT: with mic=1 mic_codec=1, the codec's registers said by rows before anything of ours is written to them */
	(void)PE_parse_boot_argn("mic_tenths", &mic_tenths, sizeof(mic_tenths));         /* EXPERIMENT: mic_tenths=1, with mic=4, what the microphone gives
	 * Darwin said by tenths of a second -- the rms, the peak and the zero crossings --, a line a second, to set against the
	 * file Darwin's recording makes (run 461) */
	(void)PE_parse_boot_argn("mic_analog", &mic_analog, sizeof(mic_analog));          /* EXPERIMENT: with mic=3, the analog combinations */
	(void)PE_parse_boot_argn("mic_combo", &mic_combo, sizeof(mic_combo));              /* EXPERIMENT: ... one of them, 1..11, alone; 0, of itself: all of them */
	(void)PE_parse_boot_argn("mic_padmode", &mic_padmode, sizeof(mic_padmode));         /* EXPERIMENT */
	mic_padmode = mic_padmode > 3 ? 0 : mic_padmode;
	codec_bias_mv = codec_bias_mv < 1000 || codec_bias_mv > 2800 ? CODEC_BIAS_MV_DEFAULT : codec_bias_mv;
	PE_parse_boot_argn("mic_sweep", &mic_sweep, sizeof(mic_sweep));
	PE_parse_boot_argn("mic_sweep_secs", &mic_sweep_secs, sizeof(mic_sweep_secs));
	mic_sweep_secs = mic_sweep_secs < 1 ? 1 : mic_sweep_secs > 60 ? 60 : mic_sweep_secs;
	/* mic_dmic=N: the DMIC listened to (0..7; default: the board's bottom microphone) */
	PE_parse_boot_argn("mic_dmic", &mic_dmic, sizeof(mic_dmic));
	/* mic_mux=N: what is written to the decimator's DMIC mux for it (default: the DMIC's number and one) */
	PE_parse_boot_argn("mic_mux", &mic_mux, sizeof(mic_mux));
	/* mic_dec=N: the decimator of the TX macro the codec DMA interface reads (0..7; default: the board's) */
	PE_parse_boot_argn("mic_dec", &mic_dec, sizeof(mic_dec));
	/* mic_lpaif=N, mic_intf=N: the codec DMA interface (default: the board's: the RXTX block, interface 4) */
	PE_parse_boot_argn("mic_lpaif", &mic_lpaif, sizeof(mic_lpaif));
	PE_parse_boot_argn("mic_intf", &mic_intf, sizeof(mic_intf));
	/* mic_div=N: the DMIC clock's divider, an index into {2, 3, 4, 6, 8, 16} (default 5: 19.2 MHz / 16 = 1.2 MHz, as the K90 has it; the
	 * stock software of the OnePlus 13 writes 0) */
	PE_parse_boot_argn("mic_div", &mic_div, sizeof(mic_div));
	/* mic_v41=N: the frame counters of the macros written as the LPASS codec v4.1 has them (default 1: bypass set while enabled; 0: the
	 * stock software's plain clear and enable) */
	PE_parse_boot_argn("mic_v41", &mic_v41, sizeof(mic_v41));
	if (mic_dmic > 7 || mic_dec > 7 || mic_lpaif == 0 || mic_lpaif > 4 || mic_intf == 0 || mic_intf > 6 || mic_div > 5) {
		say("disabled: the board's mic { } or the mic_dmic, mic_dec, mic_lpaif, mic_intf, mic_div given is not one this driver takes\n");
		level = 0;
		return;
	}
	mic_secs = mic_secs < 1 ? 1 : mic_secs > 600 ? 600 : mic_secs;
	level = level > 4 ? 4 : level;
	if (level >= 3 && !codec_blocks()) {
		say("the codec's microphone bias cannot be brought up: listened to without it\n");
		level = 2;
	}
	running = true;
	if (kernel_thread_start(mic_thread, NULL, &thread) != KERN_SUCCESS) {
		running = false;
		say("no thread\n");
		return;
	}
	thread_deallocate(thread);
}

void
hakios_mic_reach_dsp_down(void)
{
	stopping = true;
	if (running) {
		lck_mtx_lock(&mic_lock);
		hakios_blackbox_mark(0, 0xb6);  /* (the black box: the microphone's lock is taken on the way back) */
		/*
		 * (2026-12-13) The codec is let go here, under the lock, before the audio DSP is stopped and shut down -- not by the thread's
		 * last undo(), which ran beside that (run 587's marks: it between the DSP's being asked to stop and TrustZone's shutting it
		 * down). A recording takes, through the DSP's resource manager, the vote that keeps the CPU subsystem from sleeping, and
		 * the codec's supplies with it; giving that vote back is a command to the DSP, and in four runs of seven that took a
		 * movie (578, 580, 584, 586) TrustZone's shutting the DSP down never returned while it was made. With the codec held
		 * across Darwin's recordings it is undone only here; the thread's last undo() finds it gone.
		 */
		codec_held = false;
		undo();
		hakios_blackbox_mark(0, 0xc6);  /* (the black box: the microphone's path is down, the codec with it) */
		lck_mtx_unlock(&mic_lock);
	}
}
