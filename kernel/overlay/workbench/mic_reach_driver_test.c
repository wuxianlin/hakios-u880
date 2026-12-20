/*
 * The microphones' driver behind a DSP that speaks AudioReach (drivers/board/mic_reach.c) on a host: the driver is compiled
 * as it is into a host program; the registers are memory that keeps what is written (and where reads and writes went); the
 * audio DSP is a script of answers that keeps every packet it was sent, whole; its events (a read's DONE) are the test's to
 * give.  The board is the test's own: a made-up one with the feature, lpass { } and mic { }.  What is tested: the resource
 * manager is asked first and nothing of the macros is touched until every ask was given; a look writes nothing; the clocks
 * and the decimator as the stock software and the K90 have them; the two graphs' packets, word for word; four reads in
 * flight, each with the map's handle, their DONEs harvested and said; what is undone at the end; and the microphone for
 * Darwin through /dev/hakios-mic.
 *
 *   mic_reach_driver_test SCENARIO
 */
#include "fakekernel.h"
#include <unistd.h>

extern char log_text[];
extern const char *boot_args;

/* ---- registers: memory that keeps what is written, and where reads and writes went ------------------------------ */

#include "cmd_db_image.h"             /* the command database, built in this test's memory (workbench/cmd_db_image.h) */

#define CELLS   4096
static struct { uint64_t address; uint32_t value; } cells[CELLS];
static unsigned cell_count;
static uint64_t writes[CELLS];
static unsigned write_count;
static uint64_t reads[CELLS];
static unsigned read_count;
static unsigned cut_addresses;       /* reads or writes at an address without the kernel's high bits: one kept in 32 */

/*
 * What ml_io_map gives is a kernel address: 64 bits, and far above 4 GB (the kernel maps devices near the top of its
 * space).  Here too, so that a register's address kept in 32 bits is caught on the host: on the phone (2026-11-26, the
 * OnePlus 13) the SoundWire bus's pins were reached through such a one, and the first read of them was a data abort.
 */
#define KERNEL_BASE     0xfffffffb00000000ULL

static uint32_t *
cell(uint64_t address)
{
	for (unsigned i = 0; i < cell_count; i++) {
		if (cells[i].address == address) {
			return &cells[i].value;
		}
	}
	if (cell_count == CELLS) {
		abort();
	}
	cells[cell_count].address = address;
	cells[cell_count].value = 0;            /* (a place used before: nothing of the scenario before stays in it) */
	return &cells[cell_count++].value;
}

/* the SoundWire master's registers are more than memory (the codec behind them): the model's, below */
static uint32_t model_rd(uint32_t address);
static void model_wr(uint32_t address, uint32_t value);

/* The address the driver reaches a register at, back to the model's: the kernel's address minus KERNEL_BASE.  One without
 * the kernel's high bits is counted, and said once. */
static uint32_t
physical(vm_offset_t address)
{
	if ((address & ~0xffffffffULL) != KERNEL_BASE) {
		if (cut_addresses++ == 0) {
			fprintf(stderr, "FAIL: a register is reached at 0x%llx: a kernel address kept in 32 bits\n", (uint64_t)address);
		}
	}
	return (uint32_t)address;
}

uint32_t
hakios_test_rd(vm_offset_t address)
{
	uint32_t at = physical(address);

	if (read_count < CELLS) {
		reads[read_count++] = at;
	}
	return model_rd(at);
}

void
hakios_test_wr(vm_offset_t address, uint32_t value)
{
	uint32_t at = physical(address);

	if (write_count < CELLS) {
		writes[write_count++] = at;
	}
	model_wr(at, value);
}

static unsigned
written(uint64_t address)
{
	unsigned n = 0;

	for (unsigned i = 0; i < write_count; i++) {
		n += writes[i] == address;
	}
	return n;
}

/* how many reads and writes fell in [low, high) */
static unsigned
touched(uint64_t low, uint64_t high)
{
	unsigned n = 0;

	for (unsigned i = 0; i < read_count; i++) {
		n += reads[i] >= low && reads[i] < high;
	}
	for (unsigned i = 0; i < write_count; i++) {
		n += writes[i] >= low && writes[i] < high;
	}
	return n;
}

static struct hakios_board the_board;

/* the board's shape and its features' bits (the generated headers), before the test's own board */
#include "board/board.h"

/* ---- the board: the test's own ------------------------------------------------------------------------------- */

#define TX              0x06ae0000u     /* a made-up SoC's */
#define VA              0x07660000u
#define DSP_MEMORY      0x9e010000u     /* the memory's own address: 64 KiB-aligned, its low 16 bits 0 */
#define DSP_STREAM_BIT   (1ull << 32)    /* ... and what the DSP's address of it carries in 32..35 (the phone's stream 0x1001) */
#define MAP_HANDLE      0x5a5au
#define SWR             0x07630000u     /* the SoundWire master under the VA macro */
#define LPI             0x07760000u     /* the subsystem's pins */
#define TLMM            0x0f100000u     /* the SoC's pins: a page of registers each */
#define CODEC_RESET     101             /* the codec's reset pin among them */
#define CMD_DB          0x80c00000u     /* the command database, as the SoC file says of it */
#define RSC             0x0c200000u     /* RPMh's sequencer */
static const uint32_t RAILS[3] = { 0x1000, 0x2000, 0x3000 };   /* what the database tells of the codec's three supplies */

static struct hakios_board the_board = {
	.features = HAKIOS_HAS_ADSP | HAKIOS_HAS_MIC_WCD939X,
	.lpass = { .tx_macro = TX, .va_macro = VA, .va_swr = SWR, .lpi = LPI, .swr_tx_pin_count = 4, .swr_tx_pins = { 0, 1, 2, 14 } },
	.mic = { .wired = 1, .codec_reset = CODEC_RESET },
	.microphones = { .bottom = 2, .back = 0, .dec = 2, .lpaif = 1, .intf = 4, .core_count = 2, .clock_count = 3,
	    .cores = { 1, 2 }, .clocks = { { 0x307, 19200000 }, { 0x308, 19200000 }, { 0x30c, 19200000 } },
	    .codec_supply_count = 3, .codec_supplies = { "ldoa1", "bobc1", "ldoe2" }, .codec_supply_mv = { 1800, 3296, 1200 } },
	.rpmh = { .cmd_db = CMD_DB, .cmd_db_size = SIZE, .rsc = RSC, .tcs_offset = 0x1000 },
	.pins = { .tlmm = TLMM },
};

/* what is mapped as it lies: the command database (the test's own image); everything else: memory that keeps what is written */
vm_offset_t
ml_io_map(vm_offset_t phys, vm_size_t size __unused)
{
	return phys == the_board.rpmh.cmd_db ? (vm_offset_t)DB : (vm_offset_t)(KERNEL_BASE | phys);
}

const struct hakios_board *
hakios_board(void)
{
	return &the_board;
}

bool
hakios_board_has(uint32_t feature)
{
	return (the_board.features & feature) != 0;
}

#pragma GCC diagnostic ignored "-Wformat"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
const char *hakios_rpmh_send_rsc(vm_offset_t rsc, uint32_t tcs_offset, const uint32_t *address, const uint32_t *data, unsigned count);

#define KERNEL 1
#define HAKIOS_MMIO_TEST 1
#define HAKIOS_RPMH_H                   /* (rpmh.h is not read: the request to RPMh is this test's own, below) */
#include "board/mic_reach.c"
#undef printf

/* ---- the audio DSP: answers as a scenario tells it to, and every packet it was sent, whole ------------------------- */

static unsigned maps_asked;                   /* of the manager's memory maps: the first is taken, a second refused */
static bool cpu_awake;                        /* the resource manager's CPU_LPR: asked (the request taken), or not */
static uint32_t prm_refused, prm_status;      /* the scenario's: the resource the manager refuses, and the status it says */
static unsigned cores_given;                  /* the hardware cores the manager gave (never let go of in a run) */
static unsigned pins_without_awake;           /* the subsystem's own pins touched while it was not: a data abort on the phone */

struct packet {
	uint32_t port, token, opcode, length;
	uint8_t body[1024];
};
static struct packet packets[64];
static unsigned packet_count;
static unsigned reads_asked[MIC_PERIODS];
static bool reach = true;
static uint32_t refuse_opcode, refuse_status, silent_opcode;     /* the next packets of that opcode: refused, unanswered */
static unsigned refuse_times, refuse_after;
static hakios_apr_events_t events;

/* the next `times' packets with this opcode are refused with `status' */
static void
dsp_refuses(uint32_t opcode, uint32_t status, unsigned times)
{
	refuse_opcode = opcode;
	refuse_status = status;
	refuse_times = times;
	refuse_after = 0;
}

/* ... after `skip' packets of that opcode have been answered as usual */
static void
dsp_refuses_later(uint32_t opcode, uint32_t status, unsigned skip, unsigned times)
{
	dsp_refuses(opcode, status, times);
	refuse_after = skip;
}

/* the next packet with this opcode is never answered */
static void
dsp_silent(uint32_t opcode)
{
	silent_opcode = opcode;
}

bool
hakios_adsp_audio_reach(void)
{
	return reach;
}

void
hakios_adsp_apr_events_second(hakios_apr_events_t handler)
{
	events = handler;
}

bool
hakios_adsp_gpr_to(uint32_t source_port __unused, uint32_t dest_port, uint32_t token, uint32_t opcode, const void *payload,
    uint32_t length, uint32_t ms __unused, struct hakios_apr_answer *answer)
{
	struct packet *p = &packets[packet_count % 64];

	packet_count++;
	p->port = dest_port;
	p->token = token;
	p->opcode = opcode;
	p->length = length;
	memset(p->body, 0, sizeof(p->body));
	memcpy(p->body, payload, length < sizeof(p->body) ? length : sizeof(p->body));
	if (opcode == OP_READ_BUF) {
		reads_asked[token & ~READ_TOKEN]++;
	}
	if (answer == NULL) {
		/* (a read: sent, or not when the scenario says the DSP is silent) */
		return silent_opcode != opcode;
	}
	memset(answer, 0, sizeof(*answer));
	if (opcode == refuse_opcode && refuse_times > 0) {
		if (refuse_after > 0) {
			refuse_after--;                 /* (this one passes: the refusals begin later) */
		} else {
			refuse_times--;
			refuse_opcode = refuse_times > 0 ? refuse_opcode : 0;
			answer->opcode = GPR_BASIC_RSP_RESULT;
			answer->length = 8;
			answer->words[0] = opcode;
			answer->words[1] = refuse_status;
			return true;
		}
	}
	if (opcode == silent_opcode) {
		silent_opcode = 0;
		return false;
	}
	if (opcode == OP_PRM_REQUEST || opcode == OP_PRM_RELEASE) {
		const uint32_t *w = (const uint32_t *)payload;
		bool lpr = length >= 32 && w[5] == PARAM_RSC_CPU_LPR;      /* (the wrapper, the block's header, then its one word) */

		if (lpr) {
			cpu_awake = opcode == OP_PRM_REQUEST && w[5] != prm_refused;     /* (given, or refused: then nothing stands) */
		} else if (opcode == OP_PRM_REQUEST && w[5] == PARAM_RSC_HW_CORE && w[5] != prm_refused) {
			cores_given++;
		} else if (opcode == OP_PRM_RELEASE) {
			cpu_awake = false;                     /* (the hardware cores let go: the island is the manager's again) */
		}
		answer->opcode = opcode == OP_PRM_REQUEST ? OP_PRM_REQUESTED : OP_PRM_RELEASED;   /* the resource manager's answer is its own */
		answer->length = 8;                        /* ... and its payload: the resource's id, and the status */
		answer->words[0] = w[5];
		answer->words[1] = w[5] == prm_refused ? prm_status : 0;
		return true;
	}
	if (opcode == OP_MEM_MAP) {
		maps_asked++;
		answer->length = 4;
		answer->words[0] = MAP_HANDLE;
		if (maps_asked > 1) {                     /* (the same memory asked a second time: "failed", the OnePlus 13) */
			answer->opcode = GPR_BASIC_RSP_RESULT;
			answer->length = 8;
			answer->words[0] = opcode;
			answer->words[1] = 1;
		} else {
			answer->opcode = OP_MEM_MAP_DONE;     /* ... and the manager's to a map */
		}
		return true;
	}
	answer->opcode = GPR_BASIC_RSP_RESULT;
	answer->length = 8;
	answer->words[0] = opcode;
	answer->words[1] = 0;
	return true;
}

/* the memory the DSP sees */
/* ---- RPMh: the votes remembered, and what they light ---------------------------------------------------------------------- */

struct vote {
	uint32_t address, data;
};
static struct vote votes[64];
static unsigned vote_count, rails_on, rpmh_locks, lock_faults;

void hakios_rpmh_lock(void) { rpmh_locks++; }
void hakios_rpmh_unlock(void)
{
	if (rpmh_locks == 0) {
		lock_faults++;
	} else {
		rpmh_locks--;
	}
}
const char *
hakios_rpmh_send_rsc(vm_offset_t rsc __unused, uint32_t tcs_offset __unused, const uint32_t *address, const uint32_t *data,
    unsigned count)
{
	for (unsigned i = 0; i < count && vote_count < sizeof(votes) / sizeof(votes[0]); i++) {
		votes[vote_count].address = address[i];
		votes[vote_count].data = data[i];
		vote_count++;
		for (unsigned r = 0; r < 3; r++) {
			if (address[i] == RAILS[r] + 4) {
				rails_on += data[i] ? 1 : -1;
			}
		}
	}
	return NULL;
}

/* ---- the SoundWire master and the codec behind it: a model ----------------------------------------------------------------- */
/*
 * The master's registers are memory (above); what is not memory: the codec's place among the master's devices and its
 * registers, which answer over the bus only when its supplies are voted for, its reset taken high and the master's clock on
 * (codec_answers()); a read of the codec is answered with the register the last read command named, with that command's id.
 */
static uint8_t codec_regs[0x4000];            /* the codec's registers, by their 16-bit addresses */
static bool codec_there = true, codec_silent, codec_reset_high, master_clock;
static uint16_t asked_reg;                    /* of the last read command */
static uint8_t asked_id, asked_device;
static unsigned codec_writes, codec_reads;

/* on the bus: its supplies voted for, its reset taken high, the master's clock on */
static bool
codec_present(void)
{
	return codec_there && rails_on == 3 && codec_reset_high && master_clock;
}

/* ... and answering a command: unless the scenario makes it silent (its lines swapped, say) */
static bool
codec_answers(void)
{
	return codec_present() && !codec_silent;
}

static uint32_t
model_rd(uint32_t address)
{
	if (address >= LPI && address < LPI + 0x10000 && !cpu_awake && cores_given == 0) {
		pins_without_awake++;                    /* (touched with no vote for the subsystem's core: a data abort on the phone) */
	}
	if (address < SWR || address >= SWR + 0x8000) {
		return *cell(address);
	}
	switch (address - SWR) {
	case SWRM_ENUMERATOR_DEV_ID_1(1):
		return codec_present() ? 0x01170223u : 0;
	case SWRM_ENUMERATOR_DEV_ID_2(1):
		return codec_present() ? 0x0000000eu : 0;
	case SWRM_MCP_SLV_STATUS:
		return codec_present() ? 1u << 2 : 0;     /* (device 1: attached) */
	case SWRM_LINK_STATUS:
		return master_clock ? 1u : 0u;
	case SWRM_CMD_FIFO_RD_FIFO:
		codec_reads++;
		return codec_answers() ? codec_regs[asked_reg] | (uint32_t)asked_id << 8 : 0;
	default:
		return *cell(address);
	}
}

static void
model_wr(uint32_t address, uint32_t value)
{
	if (address >= LPI && address < LPI + 0x10000 && !cpu_awake && cores_given == 0) {
		pins_without_awake++;
	}
	if (address == SWR + SWRM_CMD_FIFO_WR_CMD) {
		codec_writes++;
		if (codec_answers()) {
			codec_regs[value & 0xffff] = (uint8_t)(value >> 24);
		}
	} else if (address == SWR + SWRM_CMD_FIFO_RD_CMD) {
		asked_reg = (uint16_t)(value & 0xffff);
		asked_id = (uint8_t)(value >> 16 & 0xf);
		asked_device = (uint8_t)(value >> 20 & 0xf);
	} else if (address == SWR + SWRM_CLK_CTRL) {
		master_clock = (value & 1) != 0;
	} else if (address == TLMM + 0x1000 * CODEC_RESET + 4) {
		codec_reset_high = (value & 2) != 0;
	}
	*cell(address) = value;
}

static bool dsp_memory_there = true, memory_put_back;

static uint8_t dsp_memory[MIC_PERIODS * 4096];

bool
hakios_audio_dsp_memory(uintptr_t *memory, uint64_t *dsp_address, uint32_t *bytes)
{
	if (!dsp_memory_there) {
		return false;
	}
	*memory = (uintptr_t)dsp_memory;
	*dsp_address = DSP_MEMORY | DSP_STREAM_BIT;    /* (as the phone gives it: the high word is not 0) */
	*bytes = sizeof(dsp_memory);
	return true;
}

void
hakios_audio_dsp_memory_put(void)
{
	memory_put_back = true;
}

bool hakios_audio_recording_mic(void) { return false; }
void hakios_audio_record_fed(const int16_t *frames __unused, uint32_t count __unused) { }

/* how many packets were sent to that port with that opcode */
static unsigned
sent(uint32_t port, uint32_t opcode)
{
	unsigned n = 0;

	for (unsigned i = 0; i < packet_count && i < 64; i++) {
		n += packets[i].port == port && packets[i].opcode == opcode;
	}
	return n;
}

static const struct packet *
nth(uint32_t port, uint32_t opcode, unsigned which)
{
	unsigned n = 0;

	for (unsigned i = 0; i < packet_count && i < 64; i++) {
		if (packets[i].port == port && packets[i].opcode == opcode && n++ == which) {
			return &packets[i];
		}
	}
	return NULL;
}

/* the parameter blocks of a command's packet (its wrapper's sixteen bytes, then the blocks): the one of `iid' and `id` */
static const uint32_t *
param(const struct packet *p, uint32_t iid, uint32_t id, uint32_t *words)
{
	uint32_t at = 16;
	const uint32_t *w = (const uint32_t *)p->body;

	*words = 0;
	while (at + 16 <= p->length) {
		uint32_t size = w[at / 4 + 2];

		if (w[at / 4] == iid && w[at / 4 + 1] == id) {
			*words = size / 4;
			return &w[at / 4 + 4];
		}
		at += 16 + ((size + 7u) & ~7u);
	}
	return NULL;
}

static bool
same_words(const uint32_t *got, uint32_t count, ...)
{
	va_list list;
	bool same = got != NULL;

	va_start(list, count);
	for (uint32_t i = 0; same && i < count; i++) {
		same = got[i] == (uint32_t)va_arg(list, int);
	}
	va_end(list);
	return same;
}

/* a read's DONE, as the DSP gives it: `bytes` of samples at the slot's address, with the map's handle */
static void
done(unsigned slot, uint32_t bytes)
{
	uint32_t words[14] = { 0, (uint32_t)(DSP_MEMORY + 4096 * slot), slot & 1, MAP_HANDLE, bytes };

	if (events != NULL) {
		events(0, IID_CAP_SHMEM, OP_READ_BUF_DONE, READ_TOKEN | slot, words, sizeof(words));
	}
}

/* every read asked for and not yet answered: samples into its slot and its DONE.  A slot's samples are its period's: the
 * driver harvests the periods in the order of their numbers (the slot and its round), whichever way round the asks come */
static unsigned answered[MIC_PERIODS];

static unsigned
feed_pending(void)
{
	unsigned gave = 0;

	for (unsigned s = 0; s < MIC_PERIODS; s++) {
		if (reads_asked[s] > answered[s]) {
			int16_t *samples = (int16_t *)(dsp_memory + 4096 * s);
			unsigned base = (s + MIC_PERIODS * answered[s]) * MIC_PERIOD_FRAMES;

			for (unsigned i = 0; i < MIC_PERIOD_FRAMES; i++) {
				samples[i] = (int16_t)((base + i) % 30000);
			}
			done(s, MIC_PERIOD_BYTES);
			answered[s]++;
			gave++;
		}
	}
	return gave;
}

static void
feed(unsigned periods)
{
	for (unsigned n = 0; n < periods;) {
		n += feed_pending();
		if (n < periods) {
			usleep(2000);
		}
	}
}

static const uint8_t bus_pins_found[4] = { 0, 1, 2, 14 };

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)
#define WAIT_FOR(cond, ms) do { for (int waited_ = 0; !(cond) && waited_ < (ms); waited_ += 2) { usleep(2000); } } while (0)
static unsigned log_mark;              /* where the part of the log this scenario reads begins */
#define SAID(line)      (strstr(log_text + log_mark, line) != NULL)

static void
begin(const char *args)
{
	static bool once;

	if (!once) {
		once = true;
		setbuf(stderr, NULL);
	}
	log_mark = strlen(log_text);
	packet_count = 0;
	memset(reads_asked, 0, sizeof(reads_asked));
	memset(answered, 0, sizeof(answered));
	read_count = write_count = cell_count = 0;
	refuse_opcode = silent_opcode = 0;
	reach = true;
	dsp_memory_there = true;
	memory_put_back = false;
	events = NULL;
	the_board.features = HAKIOS_HAS_ADSP | HAKIOS_HAS_MIC_WCD939X;
	the_board.microphones.bottom = 2;
	the_board.microphones.dec = 2;
	the_board.lpass.va_swr = SWR;
	mic_div = 5;
	/* the codec's model: a chip off the bus until its supplies, its reset and the master's clock have it there */
	codec_there = true;
	codec_silent = codec_reset_high = master_clock = false;
	memset(codec_regs, 0, sizeof(codec_regs));
	codec_regs[WCD_CHIP_ID1] = 1;             /* (the vendor: version 2.0) */
	codec_writes = codec_reads = maps_asked = 0;
	cpu_awake = false;
	prm_refused = prm_status = 0;
	cores_given = 0;
	pins_without_awake = 0;
	lpr_taken = false;
	island_voted = false;
	vote_count = rails_on = rpmh_locks = lock_faults = 0;
	codec_blocks_mapped = codec_held = false;
	rails_voted = 0;
	reset_released = pins_taken = master_taken = bias_taken = false;
	codec_device = 0;
	swr.base = rsc.base = 0;
	empty();
	slave(0, CMD_DB_VRM, (const struct resource[]){ { "ldoa1", RAILS[0], NULL, 0 }, { "bobc1", RAILS[1], NULL, 0 },
	    { "ldoe2", RAILS[2], NULL, 0 } }, 3);
	for (unsigned i = 0; i < 4; i++) {        /* the bus's pins as they were found: asleep */
		*cell(LPI + 0x1000 * bus_pins_found[i]) = 0x1234 + bus_pins_found[i];
		*cell(LPI + 0x1000 * bus_pins_found[i] + 4) = 0x56 + bus_pins_found[i];
	}
	mic_sweep = 0;
	mic_sweep_secs = 2;
	last_was_dead = false;
	mic_v41 = 1;
	stopping = broken = false;
	memory_taken = mic_mapped = clocks_up = false;
	dec_up = false;
	graphs_opened = graphs_started = 0;
	map_handle = 0;
	darwin_wants = 0;
	microphones_from_board();
	reads_done = read_errors = 0;
	boot_args = args;
}

static void
the_end(void)
{
	hakios_mic_reach_dsp_down();
	WAIT_FOR(!running, 4000);
	CHECK(!running, "the driver's thread ended");
}

/* ---- scenarios ---------------------------------------------------------------------------------------- */

/* a board without the feature, or a DSP that speaks APR: nothing asked, nothing touched */
static void
not_this_board(void)
{
	begin("mic=2");
	the_board.features = HAKIOS_HAS_ADSP;
	hakios_mic_reach_dsp_up();
	CHECK(!running && packet_count == 0 && SAID("lists no \"mic-wcd939x\""), "said: %s", log_text + log_mark);
	begin("mic=2");
	reach = false;
	hakios_mic_reach_dsp_up();
	CHECK(!running && packet_count == 0 && SAID("not AudioReach's"), "said: %s", log_text + log_mark);
}

/* the look: the resource manager asked first, five asks word for word, all given; the macros read and nothing written */
static void
the_look(void)
{
	const struct packet *p;
	uint32_t count;

	begin("mic=1");
	hakios_mic_reach_dsp_up();
	WAIT_FOR(!running, 4000);
	CHECK(SAID("the resource manager: 5 of 5 asks ACCEPTED") && SAID("level 1: a look") && SAID("done"), "said: %s", log_text + log_mark);
	CHECK(packet_count == 5, "five packets, and no other: %u", packet_count);
	for (unsigned i = 0; i < 5; i++) {
		p = &packets[i];
		CHECK(p->port == 2 && p->opcode == OP_PRM_REQUEST && p->token == 0, "ask %u goes to the resource manager: port %u opcode %#x",
		    i, p->port, p->opcode);
		CHECK(((const uint32_t *)p->body)[3] == p->length - 16, "ask %u: the wrapper's size is the payload's", i);
	}
	p = &packets[0];
	CHECK(same_words(param(p, 2, PARAM_RSC_HW_CORE, &count), 2, 1, 0) && count == 2, "the first: the core 1, %u words", count);
	p = &packets[1];
	CHECK(same_words(param(p, 2, PARAM_RSC_HW_CORE, &count), 2, 2, 0), "the second: the core 2");
	p = &packets[2];
	CHECK(same_words(param(p, 2, PARAM_RSC_AUDIO_HW_CLK, &count), 6, 1, 0x307, 19200000, 1, 0, 0) && count == 6, "the third: clock 0x307, %u words", count);
	p = &packets[3];
	CHECK(same_words(param(p, 2, PARAM_RSC_AUDIO_HW_CLK, &count), 5, 1, 0x308, 19200000, 1, 0), "the fourth: clock 0x308");
	p = &packets[4];
	CHECK(same_words(param(p, 2, PARAM_RSC_AUDIO_HW_CLK, &count), 5, 1, 0x30c, 19200000, 1, 0), "the fifth: clock 0x30c");
	CHECK(write_count == 0, "nothing written: %u writes", write_count);
	CHECK(touched(VA, VA + 0x2000) != 0 && touched(TX, TX + 0x2000) != 0, "the macros read: %u", read_count);
	CHECK(SAID("VA macro") && SAID("TX macro decimator 2: mux"), "said of them: %s", log_text + log_mark);
}

/* one ask refused: said which way, and the macros are not touched at all */
static void
a_vote_refused(void)
{
	begin("mic=1");
	dsp_refuses_later(OP_PRM_REQUEST, 7, 2, 1);   /* no resource, once: the third ask, the first clock's */
	hakios_mic_reach_dsp_up();
	WAIT_FOR(!running, 4000);
	CHECK(SAID("4 of 5 asks REFUSED OR UNANSWERED") && SAID("the clock 0x307 at 19200000 Hz\nmic: the clock 0x307 at 19200000 Hz: REFUSED (no resource)") &&
	    SAID("the macros are not touched"), "said: %s", log_text + log_mark);
	CHECK(packet_count == 5, "the asks after the refused one were made all the same: %u", packet_count);
	CHECK(touched(VA, VA + 0x2000) == 0 && touched(TX, TX + 0x2000) == 0, "nothing of the macros read or written");
	CHECK(!memory_put_back && memory_taken == false, "no memory taken");
}

/* one ask never answered: the same refusal by silence */
static void
a_vote_unanswered(void)
{
	begin("mic=1");
	dsp_silent(OP_PRM_REQUEST);
	hakios_mic_reach_dsp_up();
	WAIT_FOR(!running, 4000);
	CHECK(SAID("the hardware core 1\nmic: the hardware core 1: NO ANSWER within 2000 ms") && SAID("4 of 5 asks") && SAID("the macros are not touched"),
	    "said: %s", log_text + log_mark);
	CHECK(touched(VA, VA + 0x2000) == 0, "nothing of the macros touched");
}

/* the clocks and the decimator as the stock software and the K90 have them; and put back */
static void
the_clocks_and_the_decimator(void)
{
	begin("mic=2");
	(void)blocks_from_board();
	clocks_on();
	CHECK((*cell(VA + 0x0000) & 1u) == 1 && written(VA + 0x0000) == 1, "the VA macro's core clock on: %#x", *cell(VA + 0x0000));
	CHECK(*cell(VA + 0x0004) == 0x81, "its frame counter as the codec v4.1 has it: %#x", *cell(VA + 0x0004));
	CHECK((*cell(VA + 0x0080) & 2u) != 0, "the frame sync to the TX macro: %#x", *cell(VA + 0x0080));
	*cell(VA + 0x0094) = 0xff;
	clocks_on();
	CHECK((*cell(VA + 0x0094) & 0x80u) == 0, "the DMICs out of reset: %#x", *cell(VA + 0x0094));
	CHECK(*cell(VA + 0x0088) == 0x0b && *cell(VA + 0x0084) == 0, "DMIC2's pair clocked (the even one of it, at /16), no other: %#x %#x",
	    *cell(VA + 0x0088), *cell(VA + 0x0084));
	CHECK((*cell(TX + 0x0090) & 1u) == 1 && (*cell(TX + 0x0000) & 1u) == 1 && *cell(TX + 0x0004) == 0x81 &&
	    (*cell(TX + 0x0080) & 2u) != 0, "the TX macro: %#x %#x %#x %#x", *cell(TX + 0x0090), *cell(TX + 0x0000), *cell(TX + 0x0004),
	    *cell(TX + 0x0080));
	dec_on();
	CHECK(*cell(TX + 0x0114) == 0, "the decimator 2 listening to a DMIC, not the SoundWire input: %#x", *cell(TX + 0x0114));
	CHECK(*cell(TX + 0x0110) == 0x30, "to DMIC2: the mux is 3, in its field: %#x", *cell(TX + 0x0110));
	CHECK(*cell(TX + 0x0504) == 0xc0 && *cell(TX + 0x0500) == 0x24, "a DMIC, the filter at 150 Hz; clock on, 48 kHz, unmuted: %#x %#x",
	    *cell(TX + 0x0504), *cell(TX + 0x0500));
	CHECK(*cell(TX + 0x0518) == 1 && *cell(TX + 0x050c) == 0, "the filter settled, 0 dB: %#x %#x", *cell(TX + 0x0518), *cell(TX + 0x050c));
	dec_off();
	clocks_off();
	CHECK((*cell(TX + 0x0500) & 0x30u) == 0x10, "the decimator muted, its clock off: %#x", *cell(TX + 0x0500));
	CHECK((*cell(VA + 0x0088) & 1u) == 0 && (*cell(TX + 0x0000) & 1u) == 0 && (*cell(VA + 0x0000) & 1u) == 0,
	    "the DMIC's clock and the macros' clocks off: %#x %#x %#x", *cell(VA + 0x0088), *cell(TX + 0x0000), *cell(VA + 0x0000));
	/* the back microphone into decimator 1, as the K90 has its: the pins follow the board's saying */
	begin("mic=2");
	the_board.microphones.bottom = 0;
	the_board.microphones.dec = 1;
	mic_dmic = 0;
	mic_dec = 1;
	mic_mux = 1;
	(void)blocks_from_board();
	clocks_on();
	dec_on();
	CHECK(*cell(VA + 0x0084) == 0x0b && *cell(VA + 0x0088) == 0, "DMIC0's pair: %#x", *cell(VA + 0x0084));
	CHECK(*cell(TX + 0x0108) == 0x10 && *cell(TX + 0x010c) == 0, "decimator 1 to DMIC0: %#x %#x", *cell(TX + 0x0108), *cell(TX + 0x010c));
	CHECK(*cell(TX + 0x0480) == 0x24 && *cell(TX + 0x0484) == 0xc0, "its path: %#x %#x", *cell(TX + 0x0480), *cell(TX + 0x0484));
}

/* the graphs' packets, word for word: the map, the microphones' subgraph and its codec DMA interface, the capture subgraph */
static void
the_graphs_packets(void)
{
	const struct packet *p;
	uint32_t count;

	begin("mic=2");
	(void)blocks_from_board();
	CHECK(graphs_on(), "the graphs on: %s", log_text);
	CHECK(memory_taken && mic_mapped && map_handle == MAP_HANDLE, "the memory taken, the map's handle kept: %#x", map_handle);
	CHECK(packet_count == 6, "six packets: %u", packet_count);
	/* 1. the map: its payload rides bare behind the GPR header, by the memory's own address */
	p = &packets[0];
	CHECK(p->port == 1 && p->opcode == OP_MEM_MAP && p->length == 20, "the map: port %u opcode %#x, %u bytes", p->port, p->opcode,
	    p->length);
	CHECK(memcmp(p->body, "\x03\x00\x01\x00\x00\x00\x00\x00" "\x00\x00\x01\x9e" "\x01\x00\x00\x00" "\x00\x40\x00\x00", 20) == 0,
	    "the map's payload: 3, 1, none, the DSP's address (the stream's bit in its high word), 16 KB");
	/* 2. the microphones' subgraph */
	p = &packets[1];
	CHECK(p->port == 1 && p->opcode == OP_GRAPH_OPEN, "the microphones' subgraph: port %u opcode %#x", p->port, p->opcode);
	CHECK(((const uint32_t *)p->body)[3] == p->length - 16, "the wrapper's size is the payload's");
	CHECK(same_words(param(p, 1, 0x08001001, &count), 12, 1, 0x4007, 3, 0x0800100e, 4, 2, 0x0800100f, 4, 1, 0x08001010, 4, 2) &&
	    count == 12, "its properties");
	CHECK(same_words(param(p, 1, 0x08001000, &count), 16, 1, 0x4007, 4, 0x08001011, 8, 1, 0x0b001001, 0x08001012, 4, 4, 0x08001013, 4,
	    8192, 0x08001014, 4, 2) && count == 16, "its container's");
	CHECK(same_words(param(p, 1, 0x08001002, &count), 6, 1, 0x4007, 0x4007, 1, MOD_CODEC_DMA_SOURCE, IID_MIC_SOURCE), "its one module");
	CHECK(same_words(param(p, 1, 0x08001003, &count), 7, 1, IID_MIC_SOURCE, 1, 0x08001015, 8, 0, 1) && count == 8,
	    "the module's ports: no input, one output");
	CHECK(param(p, 1, 0x08001004, &count) == NULL, "no links in it");
	/* 3. the codec DMA interface: the LPAIF block, the interface and the decimator's channel from the board */
	p = &packets[2];
	CHECK(p->port == 1 && p->opcode == OP_SET_CFG, "the interface's configuration: port %u opcode %#x", p->port, p->opcode);
	CHECK(same_words(param(p, IID_MIC_SOURCE, PARAM_CODEC_DMA_INTF_CFG, &count), 3, 1, 4, 4) && count == 4, "LPAIF 1, interface 4, decimator 2's channel");
	CHECK(same_words(param(p, IID_MIC_SOURCE, PARAM_HW_EP_FRAME_SIZE_FACTOR, &count), 1, 1) && count == 2, "the frame size factor");
	CHECK(same_words(param(p, IID_MIC_SOURCE, PARAM_HW_EP_MF, &count), 3, 48000, 0x00010010, 1) && count == 4,
	    "48 kHz, 16 bits, one channel: %u words", count);
	CHECK(same_words(param(p, IID_MIC_SOURCE, PARAM_HW_EP_POWER_MODE_CFG, &count), 1, 0), "the power mode, as the K90 sends it");
	CHECK(param(p, IID_MIC_SOURCE, 0x08001233, &count) == NULL, "and no DMA_DATA_ALIGN, as upstream omits it for codec DMA");
	/* 4. the capture subgraph: the reader, the encoder, the converter, the multi-format converter, linked in a chain */
	p = &packets[3];
	CHECK(p->port == 1 && p->opcode == OP_GRAPH_OPEN, "the capture subgraph: port %u opcode %#x", p->port, p->opcode);
	CHECK(same_words(param(p, 1, 0x08001001, &count), 3, 1, 0x4003, 3) && same_words(param(p, 1, 0x08001000, &count), 2, 1, 0x4003),
	    "its properties and its container's, for its own subgraph");
	CHECK(same_words(param(p, 1, 0x08001002, &count), 12, 1, 0x4003, 0x4003, 4, MOD_RD_SHMEM, IID_CAP_SHMEM, MOD_PCM_ENC, IID_CAP_ENC,
	    MOD_PCM_CNV, IID_CAP_CNV, MOD_MFC, IID_CAP_MFC), "its four modules");
	CHECK(same_words(param(p, 1, 0x08001004, &count), 17, 4, IID_MIC_SOURCE, 1, IID_CAP_MFC, 2, IID_CAP_MFC, 1, IID_CAP_CNV, 2,
	    IID_CAP_CNV, 1, IID_CAP_ENC, 2, IID_CAP_ENC, 1, IID_CAP_SHMEM, 2) && count == 18,
	    "the links: source -> MFC -> converter -> encoder -> reader");
	/* 5. the converter's output */
	p = &packets[4];
	CHECK(p->port == 1 && p->opcode == OP_SET_CFG, "the converter's output: port %u opcode %#x", p->port, p->opcode);
	CHECK(same_words(param(p, IID_CAP_MFC, PARAM_MFC_OUTPUT_MEDIA_FORMAT, &count), 3, 48000, 0x00010010, 1) && count == 4,
	    "48 kHz, 16 bits, one channel");
	/* 6. the formats of the converter and the encoder: 16-bit Q15, interleaved, one channel */
	p = &packets[5];
	CHECK(p->port == 1 && p->opcode == OP_SET_CFG, "the formats: port %u opcode %#x", p->port, p->opcode);
	for (unsigned i = 0; i < 2; i++) {
		const uint32_t *fmt = param(p, i == 0 ? IID_CAP_CNV : IID_CAP_ENC, PARAM_PCM_OUTPUT_FORMAT_CFG, &count);

		CHECK(fmt != NULL && count == 8, "the %s's format: %u words", i == 0 ? "converter" : "encoder", count);
		if (fmt != NULL) {
			/* (the halves: bits per sample 16, one channel, 16 valid, 15 in the mantissa, Q-format; then a byte of flags and padding) */
			CHECK(fmt[0] == 1 && fmt[1] == 0x09001000 && fmt[2] == 17 && fmt[3] == 0x00010010 && fmt[4] == 0x000f0010 &&
			    fmt[5] == 0x00010001 && fmt[6] == 0x00010000 && fmt[7] == 1, "the format's words: %#x %#x %#x %#x %#x %#x %#x %#x",
			    fmt[0], fmt[1], fmt[2], fmt[3], fmt[4], fmt[5], fmt[6], fmt[7]);
		}
	}
	/* the starts: both prepared, the capture one started first */
	CHECK(graphs_start(), "started: %s", log_text);
	CHECK(packets[6].opcode == OP_GRAPH_PREPARE && packets[7].opcode == OP_GRAPH_PREPARE && packets[8].opcode == OP_GRAPH_START &&
	    packets[9].opcode == OP_GRAPH_START, "prepare, prepare, start, start");
	CHECK(same_words(param(&packets[6], 1, 0x08001005, &count), 2, 1, 0x4007) && same_words(param(&packets[7], 1, 0x08001005, &count), 2, 1, 0x4003) &&
	    same_words(param(&packets[8], 1, 0x08001005, &count), 2, 1, 0x4003) && same_words(param(&packets[9], 1, 0x08001005, &count), 2, 1, 0x4007),
	    "each naming its subgraph");
	CHECK(events != NULL, "the driver takes the DSP's events while the graphs run");
	graphs_stop();
	graphs_off();
	CHECK(sent(1, OP_GRAPH_STOP) == 2 && sent(1, OP_GRAPH_CLOSE) == 2 && events == NULL, "each stopped once and closed once, the events let go: %u %u",
	    sent(1, OP_GRAPH_STOP), sent(1, OP_GRAPH_CLOSE));
	hakios_audio_dsp_memory_put();
}

/* a graph command refused each time it is tried: nothing started, and only what was opened is closed */
static void
the_dsp_refuses_a_graph(void)
{
	begin("mic=2");
	(void)blocks_from_board();
	CHECK(graphs_on(), "on: %s", log_text);
	dsp_refuses(OP_GRAPH_PREPARE, 3, 3);      /* unsupported, every time */
	CHECK(!graphs_start() && SAID("the microphones' subgraph prepared: REFUSED (unsupported)"), "said: %s", log_text + log_mark);
	CHECK(sent(1, OP_GRAPH_PREPARE) == 3 && sent(1, OP_GRAPH_START) == 0, "asked three times, nothing started: %u", sent(1, OP_GRAPH_PREPARE));
	graphs_stop();
	CHECK(sent(1, OP_GRAPH_STOP) == 0 && sent(1, OP_GRAPH_CLOSE) == 2 && events == NULL, "nothing to stop, both closed, the events let go: %u %u",
	    sent(1, OP_GRAPH_STOP), sent(1, OP_GRAPH_CLOSE));
	hakios_audio_dsp_memory_put();
}

/* the capture's subgraph started and the microphones' not: the one stopped and both closed */
static void
half_started(void)
{
	begin("mic=2");
	(void)blocks_from_board();
	CHECK(graphs_on(), "on: %s", log_text);
	dsp_refuses_later(OP_GRAPH_START, 12, 1, 3);   /* the microphones' start: no memory, every time (the capture's one goes first) */
	CHECK(!graphs_start(), "the microphones' subgraph would not start: %s", log_text);
	CHECK(graphs_started == 2 && graphs_opened == 3, "the capture's is started: %#x %#x", graphs_started, graphs_opened);
	graphs_stop();
	CHECK(sent(1, OP_GRAPH_STOP) == 1 && sent(1, OP_GRAPH_CLOSE) == 2, "one stop, two closes: %u %u", sent(1, OP_GRAPH_STOP),
	    sent(1, OP_GRAPH_CLOSE));
}

/* opened only in part: the microphones' subgraph, and its interface refused: that one closed, and nothing else asked */
static void
half_opened(void)
{
	begin("mic=2");
	(void)blocks_from_board();
	dsp_refuses(OP_SET_CFG, 2, 1);            /* bad parameter, once */
	CHECK(!graphs_on() && graphs_opened == 1, "not on: %s", log_text);
	graphs_stop();
	CHECK(sent(1, OP_GRAPH_STOP) == 0 && sent(1, OP_GRAPH_CLOSE) == 1 && sent(1, OP_GRAPH_OPEN) == 1, "one open, one close, no stop: %u %u %u",
	    sent(1, OP_GRAPH_OPEN), sent(1, OP_GRAPH_CLOSE), sent(1, OP_GRAPH_STOP));
	hakios_audio_dsp_memory_put();
}

/* a graph command refused once and taken on the retry (K90: the DSP still draining the last transition) */
static void
a_graph_command_taken_on_retry(void)
{
	begin("mic=2");
	(void)blocks_from_board();
	CHECK(graphs_on(), "on: %s", log_text);
	CHECK(graph_cmd("prepared", OP_GRAPH_PREPARE, SG_MIC), "taken: %s", log_text);
	CHECK(sent(1, OP_GRAPH_PREPARE) == 1, "at the first ask: %u", sent(1, OP_GRAPH_PREPARE));
	dsp_refuses(OP_GRAPH_PREPARE, 18, 1);
	CHECK(graph_cmd("prepared again", OP_GRAPH_PREPARE, SG_MIC), "taken on the retry: %s", log_text);
	CHECK(sent(1, OP_GRAPH_PREPARE) == 3 && SAID("prepared again: REFUSED (need more)") && SAID("prepared again: done"),
	    "refused, then taken: %u; %s", sent(1, OP_GRAPH_PREPARE), log_text);
	graphs_off();
}

/* listened to: four reads in flight with the map's handle, their DONEs harvested, a second said, all undone at the end */
static void
listened(void)
{
	const struct packet *p;
	uint32_t count;

	begin("mic=2 mic_secs=1");
	hakios_mic_reach_dsp_up();
	WAIT_FOR(SAID("LISTENING") || !running, 6000);
	CHECK(running && SAID("LISTENING: 4 reads of 20 ms given to the DSP"), "said: %s", log_text + log_mark);
	CHECK(sent(IID_CAP_SHMEM, OP_READ_BUF) == 4, "four reads, to the reader's own port: %u", sent(IID_CAP_SHMEM, OP_READ_BUF));
	for (unsigned i = 0; i < 4; i++) {
		p = nth(IID_CAP_SHMEM, OP_READ_BUF, i);

		CHECK(p != NULL && p->port == IID_CAP_SHMEM && p->length == 32 && (p->token & READ_TOKEN) != 0 && (p->token & ~READ_TOKEN) == i,
		    "read %u: port %#x, 32 bytes (eight words, as K90's), its slot in the token: %#x", i, p ? p->port : 0, p ? p->token : 0);
		if (p != NULL) {
			const uint32_t *w = (const uint32_t *)p->body;

			CHECK(w[0] == DSP_MEMORY + 4096 * i && w[1] == (uint32_t)(DSP_STREAM_BIT >> 32) && w[2] == MAP_HANDLE &&
			    w[3] == MIC_PERIOD_BYTES && w[4] == 0 && w[5] == 0 && w[6] == 0 && w[7] == 0,
			    "read %u: the DSP's address (with the stream's bit), the handle, 1920 bytes, no metadata", i);
		}
	}
	feed(120);
	WAIT_FOR(!running, 6000);
	CHECK(SAID("second 1:") && SAID("listened; reads"), "a second's level said: %s", log_text + log_mark);
	CHECK(reads_done >= 50 && read_errors == 0, "reads done %u, errors %u", reads_done, read_errors);
	CHECK(!clocks_up && !dec_up && graphs_opened == 0 && graphs_started == 0 && !memory_taken && memory_put_back, "all undone");
	CHECK(sent(1, OP_GRAPH_STOP) >= 2 && sent(1, OP_GRAPH_CLOSE) == 2, "stopped and closed: %u %u", sent(1, OP_GRAPH_STOP),
	    sent(1, OP_GRAPH_CLOSE));
	CHECK(SAID("done"), "the end said: %s", log_text + (strlen(log_text) - log_mark > 300 ? strlen(log_text) - 300 : log_mark));
	(void)count;
}

/* nothing comes back: said within a second and a half, and stopped */
static void
nothing_heard(void)
{
	begin("mic=2 mic_secs=5");
	hakios_mic_reach_dsp_up();
	WAIT_FOR(!running, 8000);
	CHECK(SAID("NO READ HAS COME BACK in 1.5 s") && SAID("STOPPED") && !running, "said: %s", log_text + log_mark);
	CHECK(!clocks_up && !dec_up && graphs_opened == 0 && memory_put_back, "all undone all the same");
}

/* a DONE that is not as it should be (a status, the handle of another map): an error, counted, and the read asked again */
static void
a_done_not_as_it_should_be(void)
{
	uint32_t words[14] = { 1, DSP_MEMORY, 0, MAP_HANDLE, 3840 };

	begin("mic=2 mic_secs=1");
	hakios_mic_reach_dsp_up();
	WAIT_FOR(reads_asked[0] > 0, 6000);
	if (events != NULL) {
		events(0, IID_CAP_SHMEM, OP_READ_BUF_DONE, READ_TOKEN | 0, words, sizeof(words));        /* a status */
		words[0] = 0;
		words[3] = MAP_HANDLE + 1;
		events(0, IID_CAP_SHMEM, OP_READ_BUF_DONE, READ_TOKEN | 1, words, sizeof(words));        /* another map's handle */
		words[3] = MAP_HANDLE;
		words[1] += 4096;
		events(0, IID_CAP_SHMEM, OP_READ_BUF_DONE, READ_TOKEN | 2, words, sizeof(words));        /* another slot's address */
	}
	feed(100);
	WAIT_FOR(!running, 8000);
	CHECK(read_errors >= 3 && SAID("second 1:") && SAID("a read's DONE not as it should be"), "three errors counted and the first said, the rest heard: errors %u; %s",
	    read_errors, log_text + log_mark);
}

/* the sweep: every combination tried one after the other, each listened to, said of and undone, and the end reached */
static void
the_sweep(void)
{
	begin("mic=2 mic_sweep=1 mic_sweep_secs=1");
	hakios_mic_reach_dsp_up();
	/* (the driver's time is real: a second of it is some twenty of the DSP's here; nothing is waited for: the driver may be done) */
	for (int waited = 0; running && waited < 80000; waited += 2) {
		feed_pending();
		usleep(2000);
	}
	CHECK(!running, "the sweep ended");
	CHECK(SAID("the sweep: 12 of 12 combinations with something heard"), "said at the end: %s", log_text + (strlen(log_text) > 260 ? strlen(log_text) - 260 : 0));
	CHECK(SAID("sweep 1: DMIC 2 into decimator 2, the clock's divider 5, the frame counters as the codec v4.1 has them") &&
	    SAID("sweep 4: DMIC 0 into decimator 2, the clock's divider 0, the frame counters plain"), "each combination named");
	CHECK(packet_count > 10 * 60 && sent(1, OP_GRAPH_CLOSE) == 2,   /* (the DSP keeps the last sixty-four packets: the last one's graphs closed) */
	    "ten combinations' commands and reads (%u packets), the last one's graphs closed: %u", packet_count, sent(1, OP_GRAPH_CLOSE));
	CHECK(!clocks_up && !dec_up && graphs_opened == 0 && graphs_started == 0 && mic_mapped && map_handle == MAP_HANDLE && !memory_taken,
	    "all undone at the end but the DSP's map of the memory (it stays: asked a second time it is refused)");
	CHECK(maps_asked == 1, "the memory mapped once, for all ten: %u", maps_asked);
}

/* ---- the codec (mic=3) ---------------------------------------------------------------------------------------------- */

/* what its bring-up leaves, register for register: the supplies, the reset pin, the bus's pins, the master, the codec */
static void
the_codec_up(void)
{
	CHECK(rails_on == 3 && vote_count == 9, "three supplies voted for, three words each: %u votes", vote_count);
	CHECK(votes[0].address == RAILS[0] && votes[0].data == 1800 && votes[1].address == RAILS[0] + 8 && votes[1].data == 7 &&
	    votes[2].address == RAILS[0] + 4 && votes[2].data == 1 && votes[3].data == 3296 && votes[6].data == 1200,
	    "each: the voltage, the mode 7, enabled, by the board's saying");
	CHECK(codec_reset_high && *cell(TLMM + 0x1000 * CODEC_RESET) == 0x280 && *cell(TLMM + 0x1000 * CODEC_RESET + 4) == 2,
	    "the reset pin taken high: an output at 6 mA (%#x, %u)", *cell(TLMM + 0x1000 * CODEC_RESET), *cell(TLMM + 0x1000 * CODEC_RESET + 4));
	CHECK(*cell(LPI + 0x1000 * 0) == 0x1005 && *cell(LPI + 0x1000 * 1) == 0x1006 && *cell(LPI + 0x1000 * 2) == 0x1005 &&
	    *cell(LPI + 0x1000 * 14) == 0x1005, "the bus's pins: the bus's function, 2 mA, the slew rate as found (bit 12 of what was there); the clock's and two data pins' "
	    "pull-down, the first data pin's hold: %#x %#x %#x %#x",
	    *cell(LPI + 0x1000 * 0), *cell(LPI + 0x1000 * 1), *cell(LPI + 0x1000 * 2), *cell(LPI + 0x1000 * 14));
	CHECK(*cell(LPI + 0x1000 * 0 + 4) == 0 && *cell(LPI + 0x1000 * 1 + 4) == 0 && *cell(LPI + 0x1000 * 2 + 4) == 0 &&
	    *cell(LPI + 0x1000 * 14 + 4) == 0, "none of them an output of the pin block");
	CHECK(*cell(LPI + 0x1000 * 6) == 0x2c4 && *cell(LPI + 0x1000 * 8) == 0x2c4 && *cell(LPI + 0x1000 * 6 + 4) == 2 &&
	    *cell(LPI + 0x1000 * 8 + 4) == 2, "the microphones' pads: each pair's clock is function 1, 8 mA, an output driven high: %#x %#x",
	    *cell(LPI + 0x1000 * 6), *cell(LPI + 0x1000 * 8));
	CHECK(*cell(LPI + 0x1000 * 7) == 0xc4 && *cell(LPI + 0x1000 * 9) == 0xc4 && *cell(LPI + 0x1000 * 7 + 4) == 0 &&
	    *cell(LPI + 0x1000 * 9 + 4) == 0, "and each pair's data is function 1, 8 mA, an input: %#x %#x", *cell(LPI + 0x1000 * 7),
	    *cell(LPI + 0x1000 * 9));
	CHECK(*cell(LPI + 0x1000 * 12) == 0x2c4 && *cell(LPI + 0x1000 * 12 + 4) == 2 && *cell(LPI + 0x1000 * 13) == 0xc4 &&
	    *cell(LPI + 0x1000 * 13 + 4) == 0, "and the third pair's (gpio12 a clock, gpio13 data) the same: %#x %#x %#x %#x", *cell(LPI + 0x1000 * 12),
	    *cell(LPI + 0x1000 * 12 + 4), *cell(LPI + 0x1000 * 13), *cell(LPI + 0x1000 * 13 + 4));
	CHECK((*cell(VA + 0x0008) & 3u) == 1u, "the VA macro's SoundWire clock on, its reset set as the vendor leaves it: %#x", *cell(VA + 0x0008));
	CHECK(master_clock && *cell(SWR + SWRM_CLK_CTRL) == 1 && *cell(SWR + SWRM_COMP_CFG) == 3, "the master's clock on, its configuration on");
	CHECK(*cell(SWR + SWRM_MCP_FRAME_CTRL_BANK0) == (1u << 3 | 47u << 16) && *cell(SWR + SWRM_ENUMERATOR_CFG) == 1 &&
	    *cell(SWR + SWRM_LINK_MANAGER_EE) == 1 && *cell(SWR + SWRM_CMD_FIFO_CFG) == 0x80000003u && *cell(SWR + SWRM_INTERRUPT_EN) == 0x1fdfd,
	    "the master: 50 rows by 2 columns at the sync 48, the devices found by itself, our environment, three tries and the last bit, its interrupts: %#x %#x %#x %#x %#x",
	    *cell(SWR + SWRM_MCP_FRAME_CTRL_BANK0), *cell(SWR + SWRM_ENUMERATOR_CFG), *cell(SWR + SWRM_LINK_MANAGER_EE), *cell(SWR + SWRM_CMD_FIFO_CFG),
	    *cell(SWR + SWRM_INTERRUPT_EN));
	CHECK(codec_device == 1 && asked_device == 1, "the codec is device 1: every command goes to it");
	CHECK(codec_regs[WCD_SCP_INTR_STATUS_CLEAR] == 0xff && codec_regs[WCD_SCP_INTR_MASK] == 0x04, "on its coming on the bus: its statuses cleared, its interrupts masked but one");
	CHECK(codec_regs[WCD_VBG_FINE_ADJ] == 0xa5 && codec_regs[WCD_INTR_MASK_0] == 0xff && codec_regs[WCD_INTR_MASK_0 + 1] == 0xff &&
	    codec_regs[WCD_INTR_MASK_0 + 2] == 0xff, "its fine adjustment, and every interrupt masked");
	CHECK(codec_regs[WCD_BIAS] == 0x80 && codec_regs[WCD_MICB1_TEST_CTL_1] == 0xe0, "the bias and its test control: %#x %#x", codec_regs[WCD_BIAS],
	    codec_regs[WCD_MICB1_TEST_CTL_1]);
	CHECK(codec_regs[WCD_CDC_DIG_CLK_CTL] == 0xf0 && codec_regs[WCD_CDC_ANA_CLK_CTL] == 0x10 && codec_regs[WCD_CDC_ANA_TX_CLK_CTL] == 0x01,
	    "the clocks the bias's path asks of the codec");
	CHECK(codec_regs[WCD_MICB1_TEST_CTL_2] == 1 && codec_regs[WCD_MICB2_TEST_CTL_2] == 1 && codec_regs[WCD_MICB3_TEST_CTL_2] == 1 &&
	    codec_regs[WCD_MICB4_TEST_CTL_2] == 1, "the four biases' own");
	CHECK(codec_regs[WCD_MICB1] == 0x62 && codec_regs[WCD_MICB3] == 0x62, "MIC BIAS1 and MIC BIAS3 on at 2700 mV (the code 0x22, enabled): %#x %#x",
	    codec_regs[WCD_MICB1], codec_regs[WCD_MICB3]);
	CHECK(cpu_awake && lpr_taken, "the CPU subsystem asked kept from sleeping for the pins, and taken (the manager's answer is its own: nothing said)");
	CHECK(SAID("the codec is device 1 on the bus (ID 0xe01170223, status 1)") && SAID("the codec's CHIP_ID1 (0x3402) = 0x1") &&
	    SAID("the codec's MIC BIAS1 and MIC BIAS3 are ON at 2700 mV: MICB1 (0x3022) = 0x62, MICB3 (0x3025) = 0x62, the bias (0x3001) = 0x80"),
	    "said: %s",
	    log_text + (strlen(log_text) - log_mark > 500 ? strlen(log_text) - 500 : log_mark));
}

/* ... and what its undo leaves: everything as before, the bias's voltage kept */
static void
the_codec_down(bool bias_was_on)
{
	CHECK(codec_regs[WCD_MICB1] == (bias_was_on ? 0x22 : 0x00) && codec_regs[WCD_MICB3] == (bias_was_on ? 0x22 : 0x00),
	    "MIC BIAS1 and MIC BIAS3 off, what was written of their voltage kept: %#x %#x", codec_regs[WCD_MICB1], codec_regs[WCD_MICB3]);
	CHECK(!master_clock && *cell(SWR + SWRM_CLK_CTRL) == 0 && *cell(SWR + SWRM_COMP_CFG) == 0 && *cell(SWR + SWRM_INTERRUPT_EN) == 0,
	    "the master off");
	CHECK(!codec_reset_high && *cell(TLMM + 0x1000 * CODEC_RESET) == 0x200 && *cell(TLMM + 0x1000 * CODEC_RESET + 4) == 0,
	    "the codec in reset: its pin low, at 2 mA (%#x)", *cell(TLMM + 0x1000 * CODEC_RESET));
	CHECK(*cell(LPI + 0x1000 * 0) == 0x1234 && *cell(LPI + 0x1000 * 1) == 0x1235 && *cell(LPI + 0x1000 * 2) == 0x1236 &&
	    *cell(LPI + 0x1000 * 14) == 0x1242 && *cell(LPI + 0x1000 * 14 + 4) == 0x56 + 14 && *cell(LPI + 0x1000 * 0 + 4) == 0x56,
	    "the bus's pins as they were found");
	CHECK(rails_on == 0 && vote_count == 12, "the three supplies let go, the last first: %u votes in all", vote_count);
	CHECK(pins_without_awake == 0 && !cpu_awake && !lpr_taken, "the subsystem's own pins touched only while the CPU subsystem was kept awake (%u times not), and it may sleep again",
	    pins_without_awake);
	CHECK(votes[9].address == RAILS[2] + 4 && votes[9].data == 0 && votes[11].address == RAILS[0] + 4, "the last supply's enable off first");
	CHECK(rpmh_locks == 0 && lock_faults == 0 && !bias_taken && !master_taken && !pins_taken && !reset_released, "nothing of it held: RPMh's lock %u, let go without one %u",
	    rpmh_locks, lock_faults);
}

/* the codec up by hand and its MIC BIAS1 on; the microphone listened to; all of it undone */
static void
the_codec_bias(void)
{
	begin("mic=3 mic_secs=1");
	hakios_mic_reach_dsp_up();
	WAIT_FOR(SAID("LISTENING") || !running, 8000);
	CHECK(running && SAID("level 3: the codec's microphone bias put on, the microphone listened to; then all undone") && SAID("LISTENING"),
	    "said: %s", log_text + log_mark);
	the_codec_up();
	feed(120);
	WAIT_FOR(!running, 8000);
	CHECK(SAID("listened; reads"), "listened to: %s", log_text + (strlen(log_text) - log_mark > 300 ? strlen(log_text) - 300 : log_mark));
	the_codec_down(true);
	CHECK(!clocks_up && !dec_up && graphs_opened == 0 && memory_put_back, "the rest undone too");
}

/* a codec that does not come on the bus (held off by its maker, or dead): said, the microphone not listened to, all put back */
static void
the_codec_absent(void)
{
	begin("mic=3 mic_secs=1");
	codec_there = false;
	hakios_mic_reach_dsp_up();
	WAIT_FOR(!running, 8000);
	CHECK(!running && SAID("the codec did not show up on the bus: the master has seen") && SAID("STOPPED") && !SAID("LISTENING"), "said: %s",
	    log_text + log_mark);
	the_codec_down(false);
}

/* on the bus but answering nothing over it (the SoundWire lines swapped, say): said of the first register, nothing put on */
static void
the_codec_silent(void)
{
	begin("mic=3 mic_secs=1");
	codec_silent = true;
	hakios_mic_reach_dsp_up();
	WAIT_FOR(!running, 8000);
	CHECK(!running && SAID("SoundWire: device 1 register 0x3029: no answer") && !SAID("LISTENING") && codec_regs[WCD_MICB1] == 0, "said: %s",
	    log_text + log_mark);
	the_codec_down(false);
}

/* a board that does not say where the codec's master is: said, and listened to without the bias */
static void
the_codec_unsaid(void)
{
	begin("mic=3 mic_secs=1");
	the_board.lpass.va_swr = 0;
	hakios_mic_reach_dsp_up();
	WAIT_FOR(SAID("LISTENING") || !running, 8000);
	CHECK(SAID("the SoC file does not say where the SoundWire master the codec hangs off is (lpass { } va-swr)") &&
	    SAID("the codec's microphone bias cannot be brought up: listened to without it"), "said: %s", log_text + log_mark);
	CHECK(vote_count == 0 && codec_writes == 0 && !codec_reset_high, "nothing of the codec touched: %u votes, %u commands", vote_count, codec_writes);
	feed(120);
	WAIT_FOR(!running, 8000);
	CHECK(SAID("listened; reads"), "listened to without it");
}

/* the manager refuses to keep the CPU subsystem awake: said; the hardware cores' votes stand, and the pins are touched */
static void
the_manager_refuses_the_sleep_vote(void)
{
	begin("mic=3 mic_secs=1");
	prm_refused = PARAM_RSC_CPU_LPR;
	prm_status = 3;
	hakios_mic_reach_dsp_up();
	WAIT_FOR(SAID("LISTENING") || !running, 8000);
	CHECK(SAID("the CPU subsystem kept from sleeping, for the subsystem's own pins (the resource manager's CPU_LPR): REFUSED (the manager's status 3)") &&
	    SAID("LISTENING"), "said: %s", log_text + log_mark);
	CHECK(!lpr_taken && !cpu_awake && island_voted && cores_given == 2 && codec_reset_high && codec_regs[WCD_MICB1] == 0x62 &&
	    pins_without_awake == 0, "without it: the codec up on the cores' votes (MICB1 %#x), the CPU subsystem not kept awake",
	    codec_regs[WCD_MICB1]);
	feed(120);
	WAIT_FOR(!running, 8000);
	CHECK(SAID("listened; reads") && rails_on == 0 && !codec_reset_high, "listened to, and all undone");
}

/* the manager refuses the hardware cores: said of each; nothing of the macros, the codec or the pins is touched */
static void
the_manager_refuses_the_cores(void)
{
	begin("mic=3 mic_secs=1");
	prm_refused = PARAM_RSC_HW_CORE;
	prm_status = 0x19;
	hakios_mic_reach_dsp_up();
	WAIT_FOR(!running, 8000);
	CHECK(!running && SAID("the hardware core 1: REFUSED (the manager's status 25)") && SAID("the hardware core 2: REFUSED (the manager's status 25)") &&
	    SAID("the resource manager: 3 of 5 asks REFUSED OR UNANSWERED") &&
	    SAID("the resource manager's votes were not all given: the macros are not touched"), "said: %s", log_text + log_mark);
	CHECK(!clocks_up && !dec_up && vote_count == 0 && codec_writes == 0 && pins_without_awake == 0 && !cpu_awake && !lpr_taken &&
	    !island_voted && cores_given == 0, "nothing touched: %u votes, %u commands, %u pins", vote_count, codec_writes, pins_without_awake);
}

/* the sweep with the codec's bias: the codec up once for all twelve combinations, and undone once */
static void
the_sweep_with_the_codec(void)
{
	begin("mic=3 mic_sweep=1 mic_sweep_secs=1");
	hakios_mic_reach_dsp_up();
	for (int waited = 0; running && waited < 80000; waited += 2) {
		feed_pending();
		usleep(2000);
	}
	CHECK(!running && SAID("the sweep: 12 of 12 combinations with something heard"), "said at the end: %s",
	    log_text + (strlen(log_text) > 260 ? strlen(log_text) - 260 : 0));
	CHECK(vote_count == 12 && maps_asked == 1 && rails_on == 0 && codec_regs[WCD_MICB1] == 0x22 && !codec_reset_high && !master_clock,
	    "the codec's supplies voted for and let go once (%u votes), the memory mapped once (%u), the bias off, the codec in reset", vote_count, maps_asked);
	CHECK(strstr(log_text + (strlen(log_text) > 8000 ? strlen(log_text) - 8000 : 0), "keep the DSP's handle 0x5a5a") != NULL,
	    "the last combinations keep the map (the first's lines have left the log)");
}

/* the microphone for Darwin: the device made, the path up while it is open, the samples given in order, and the graphs, the
 * decimator and the ADC down on close -- the codec, its bus, its clocks and its supplies held for the run */
static void
the_microphone_for_darwin(void)
{
	static int16_t got[4800];
	struct uio uio;
	unsigned n;

	begin("mic=4");
	hakios_mic_reach_dsp_up();
	WAIT_FOR(SAID("IS DARWIN'S") || !running, 4000);
	CHECK(running && SAID("IS DARWIN'S (/dev/hakios-mic)"), "the device made: %s", log_text + log_mark);
	CHECK(!clocks_up && reads_asked[0] == 0, "nothing up while Darwin has it closed");
	CHECK(mic_dev_open(0, 0, 0, NULL) == 0, "opened");
	WAIT_FOR(SAID("LISTENING for Darwin") || !running, 6000);
	CHECK(running && clocks_up && dec_up && graphs_started == 3 && SAID("Darwin records (1)"), "the path up: %s", log_text + log_mark);
	feed(120);
	/* the first read: 40 ms behind the DSP, what has come, in order */
	memset(got, 0, sizeof(got));
	uio = (struct uio){ .base = (char *)got, .resid = 4800 * 2, .to_kernel = false };
	(void)mic_dev_read(0, &uio, 0);
	n = (4800 * 2 - (unsigned)uio_resid(&uio)) / 2;      /* (what is left is in bytes) */
	CHECK(n == RING_KEEP, "the first read gives the 40 ms kept back: %u of %u frames", n, RING_KEEP);
	for (unsigned i = 1; i < n; i++) {
		if (got[i] != (got[i - 1] + 1) % 30000) {
			CHECK(false, "the samples in order, each the next: at %u: %d then %d", i, got[i - 1], got[i]);
			break;
		}
	}
	CHECK(mic_dev_close(0, 0, 0, NULL) == 0, "closed");
	/* (the summary is said before the path is undone: wait for the undo itself.  The codec, its bus, its clocks, its supplies and
	 * the memory stay up for the run -- 2026-12-12, run 459: taken down as a sweep's end takes them down and brought up again, the
	 * codec did not come back --: after a recording the graphs, the decimator and the ADC are undone, and the rest when the run ends) */
	WAIT_FOR(SAID("Darwin's recording 1 ended") && !dec_up && graphs_opened == 0 && !analog_up, 6000);
	CHECK(SAID("Darwin's recording 1 ended after") && !dec_up && graphs_opened == 0 && !analog_up, "the path down, the codec held: %s",
	    log_text + log_mark);
	/* (the periods' memory is given back after a recording as ever; the DSP's map of it stays) */
	CHECK(clocks_up && codec_up && codec_held && mic_mapped && memory_put_back && !memory_taken,
	    "the codec, its bus, its clocks, its supplies and the map of its memory stay up for the run: clocks %d, codec %d, held %d, mapped %d, memory back %d, taken %d",
	    clocks_up, codec_up, codec_held, mic_mapped, memory_put_back, memory_taken);
	CHECK(sent(1, OP_GRAPH_CLOSE) >= 2, "closed: %u", sent(1, OP_GRAPH_CLOSE));
	the_end();
	CHECK(SAID("done") && !clocks_up && !codec_up && !codec_held && memory_put_back, "the end, all of it let go: %s",
	    log_text + (strlen(log_text) > 200 ? strlen(log_text) - 200 : 0));
}

/* what the sweep counts as heard: a whole second that was not dead, after a listen that was not cut short; a part of a second
 * decides nothing (the OnePlus 13, 2026-11-26: 49 of 50 periods, every sample a rail, was told "SOMETHING IS HEARD") */
static void
what_counts_as_heard(void)
{
	begin("mic=0");
	CHECK(heard_of(true, true, false), "a whole second, not dead: heard");
	CHECK(!heard_of(true, false, false), "no whole second: not heard, whatever the part of it was");
	CHECK(!heard_of(true, true, true) && !heard_of(false, true, false), "a dead second, or a listen cut short: not heard");
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "not_this_board", not_this_board },
		{ "the_look", the_look }, { "a_vote_refused", a_vote_refused }, { "a_vote_unanswered", a_vote_unanswered },
		{ "the_clocks_and_the_decimator", the_clocks_and_the_decimator },
		{ "the_graphs_packets", the_graphs_packets }, { "the_dsp_refuses_a_graph", the_dsp_refuses_a_graph }, { "half_started", half_started }, { "half_opened", half_opened },
				{ "a_graph_command_taken_on_retry", a_graph_command_taken_on_retry },
		{ "listened", listened }, { "nothing_heard", nothing_heard }, { "a_done_not_as_it_should_be", a_done_not_as_it_should_be },
		{ "the_sweep", the_sweep },
		{ "the_codec_bias", the_codec_bias }, { "the_codec_absent", the_codec_absent }, { "the_codec_silent", the_codec_silent },
		{ "the_codec_unsaid", the_codec_unsaid },
	{ "the_manager_refuses_the_sleep_vote", the_manager_refuses_the_sleep_vote }, { "the_manager_refuses_the_cores", the_manager_refuses_the_cores },
	{ "the_sweep_with_the_codec", the_sweep_with_the_codec },
	{ "the_microphone_for_darwin", the_microphone_for_darwin },
	{ "what_counts_as_heard", what_counts_as_heard },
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
			scenarios[i].run();
			CHECK(cut_addresses == 0, "%u reads or writes at an address without the kernel's high bits", cut_addresses);
			fprintf(stderr, "%-32s %s\n", argv[1], failures ? "FAILED" : "ok");
			return failures ? 1 : 0;
		}
	}
	fprintf(stderr, "no scenario %s\n", argv[1]);
	return 2;
}
