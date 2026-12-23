/*
 * The GPU of the Alldocube U880 (SM7675, "cliffs"): an Adreno 732 (chip id 0x43030b00, the vendor's gen7_11_0: an
 * a7xx of the second generation in Linux's terms, ADRENO_7XX_GEN2 -- "the a740 family" -- behind a GMU). The first
 * steps of bringing it up, in the way the reference port brought up another a7xx, an Adreno 750 (its
 * bsd/dev/shennong_adreno.c: the same 23 steps and framework, with this GPU's values): one step at a time, reads
 * before writes, every access said in the log before it is made (the loader, watching from another core with
 * bootcpu=N, keeps the end of the log through a silent reset). Nothing here runs unless the board is the U880 and
 * a boot-arg asks for it: sgpu=N asks for steps 1 to N.
 *
 * Mainline Linux is the specification for every number (drivers/gpu/drm/msm/adreno/, drivers/clk/qcom/
 * gcc-cliffs.c and gpucc-cliffs.c, drivers/firmware/qcom/, the register database a6xx.xml and a6xx_gmu.xml),
 * and for this GPU among them: a7xx_catalog.c's entry for 0x43030b00 and a6xx_gmu.c's two branches for it (the
 * GMU's clock at 220 MHz, TrustZone's request). Each is quoted beside its #define. Where its blocks are, the
 * tablet's own device tree says (qcom,kgsl-3d0@3d00000, qcom,gmu@3d69000, kgsl-smmu@3da0000,
 * clock-controller@3d90000 "qcom,cliffs-gpucc", qfprom@221c8000, the reserved memory aop_cmd_db_region@81c60000
 * and gpu_microcode_region@9899a000).
 *
 * The steps, and what each touches:
 *
 *   1  reads   what feeds the GPU from outside: its clocks in the global clock controller (GCC, whose registers
 *              answer always), and the names and levels RPMh knows its supplies by (the boot loader's command
 *              database, which is memory)
 *   2  reads   nothing, unless sgpu_fuses=1: this GPU has no speed-bin cell in the tablet's tree and none in
 *              Linux's catalog, so its speed bin is 0. With the boot-arg, the first 0x100 bytes of the fuses
 *   3  reads   GCC's gcc_qmip_gpu_ahb_clk (0x71008); then the GPU's clock controller (GPUCC) as the boot loader
 *              left it -- power switches, PLLs, clocks -- but only if that clock reads on or hardware-gated;
 *              else it says so, and the ladder ends there. sgpu_write=1 lets it turn that clock on first, the one
 *              write this step can make (off again at the end, unless sgpu_keep=1)
 *   ---------- steps 1 to 3 write nothing unless sgpu_write=1 is given: the first run is read-only ------------
 *   4  writes  POWER: the CX half of the GPU block on (gpu_cc_cx_gdsc): everything but the 3D core -- the GMU,
 *              the bus interface, the GPU's SMMU
 *   5  writes  CLOCKS and a PLL: the GPU's tap of the global 600 MHz PLL (GPLL0); the GMU's clock at 220 MHz from
 *              the GPU's own PLL 1, which it brings to 440 MHz as Linux's GPUCC driver configures it (with
 *              sgpu_gmu_xo=1: the crystal's 19.2 MHz row, and no PLL is touched); the hub's clock at 200 MHz from
 *              GPLL0; and the clocks of the GMU, the hub, the register bus and the SMMU on -- first, with sgpu_rails=1,
 *              the rails held as Linux's GPUCC probe holds them (cx.lvl and mx.lvl at SVS, mxc.lvl at NOM) -- the nodes' own
 *              (the tree's GMU: "gmu", "cxo", "axi", "memnoc", "ahb", "hub"; its GPU: "memnoc", "snoc", "ahb";
 *              its SMMU: "hlos", "bus", "iface", "ahb"); nothing that no node asks for
 *   6  reads   the first words from the GPU block itself, now that it has power and clocks: the GMU's registers,
 *              the bus interface (GBIF, in the CX half), the GMU's own channel to RPMh (RSCC)
 *   7  asks    TRUSTZONE what Linux asks it for this GPU before the GMU starts (a6xx_gmu_secure_init): to program
 *              the GPU's access controlled registers and its BCL (QCOM_SCM_GPU_ALWAYS_EN_REQ | QCOM_SCM_GPU_BCL_EN_REQ);
 *              and reads the GMU's always-on counters and whether its memories were kept
 *   8  reads   the SMMU in front of the GPU: its ID registers, and which stream goes where
 *   9  reads   that SMMU's first translation context
 *  10  writes  two words into the GMU's data memory and reads them back: the way its firmware goes
 *  11  writes  page tables for the memory the GMU's firmware (fw/gen71100_gmu.bin of the small image) asks for,
 *              with its log and message page, and the SMMU: context 1 with those tables, the GMU's requests
 *              (stream 5) sent through it
 *  12  writes  the GMU's firmware into its own memories and into that memory
 *  13  writes  the GMU's channel to RPMh: its RSC's handshake and sequencer, the GPU's PDC started
 *  14  writes  the GMU's configuration, and lets its processor out of reset: the firmware runs
 *  15  writes  the request to take up its message queues ("HFI")
 *  16  talks   to the GMU, as Linux does to an a7xx's: the table of the 3D core's speeds with the supply votes
 *              they need (the tablet's: 255 to 950 MHz), the bus table, "start the core firmware", "start", the
 *              speed wanted (boot-arg sgpu_speed=N, default the lowest)
 *  17  asks    the GMU to power the 3D core ("GPU_SET": its rail, clock and bus votes in RPMh), and reads the
 *              core's first registers
 *  18  writes  the 3D core's translation context (SMMU context 0, its stream 0), with its ring and its microcode
 *              (fw/gen71100_sqe.fw) in it
 *  19  asks    TRUSTZONE to load the zap shader (fw/gen71100_zap.mbn; and first to give up the one a kernel
 *              before this one may have left)
 *  20  writes  the 3D core's registers as Linux's hw_init does for an a7xx that is not an A750; starts its command
 *              processor and gives it its first commands (a7xx_cp_init)
 *  21  commands the 3D core out of secure mode (it asks the zap shader), and to write a word into a page of ours
 *  22  commands the 3D core's 2D engine to fill a picture the panel's size with three bands of colour in memory
 *              of ours, and shows it on the panel
 *  23  draws a triangle with the 3D pipeline into that picture, with a vertex and a fragment shader of ours (the
 *              state turnip, Mesa's Vulkan driver, gives this generation for its shader blits), and shows it
 * What steps 4 and 5 turned on is turned off again in reverse when the steps are over (boot-arg sgpu_keep=1: left
 * on), so that every run starts from what the tablet's own start leaves. What steps 11 to 23 started is stopped
 * again before CX goes off, in Linux's order (a6xx_gmu_shutdown): the GPU block's bus halted and let go, the 3D
 * core given back, the GMU told to drop its votes ("prepare slumber") and held in reset, the zap shader given up,
 * the GMU's RSC asleep, the streams sent nowhere; and at the very end the GMU's clock is parked on the crystal
 * before the PLL it ran from is stopped, as Linux parks a shared clock before it disables its parent.
 *
 * THE FIRST RUN IS READ-ONLY BY CONSTRUCTION. sgpu=1, sgpu=2 and sgpu=3 -- without sgpu_write=1 and sgpu_fuses=1 --
 * make no write at all. What they read: GCC (whose registers answer always: Linux's clock drivers read a clock's
 * control register to learn its state before anything of theirs is enabled, and this kernel's touch screen driver
 * reads and writes GCC on this tablet); the command database (memory the boot loader left, which this kernel's
 * RPMh lookups read on this tablet); and the GPUCC, and only while gcc_qmip_gpu_ahb_clk reads on or hardware-gated
 * -- for a register of a block whose clock is off never answers, and the core that reads it waits for ever
 * (board/adreno.c says how that was seen). Before the first read of every block the log says which clock or power
 * state makes it safe. Every step from 4 on writes power, clock, PLL, SMMU, GMU or TrustZone state: one step per run,
 * each seen on the tablet before the next is taken.
 *
 * The firmware is in the small image (userland/build.sh puts it into fw/): gen71100_gmu.bin (80680 bytes, 15
 * blocks), gen71100_sqe.fw (67348 bytes) and gen71100_zap.mbn (12088 bytes: the tablet's own, signed with the
 * vendor's key) -- the three Linux's a7xx_catalog.c names for this chip. The tablet keeps them in /vendor/firmware.
 *
 * Boot-args: sgpu=N steps 1 to N; sgpu_new=K steps K to N are new, and each of their accesses is said and paused
 * for (default: step N's alone); sgpu_pause=MS that pause; sgpu_keep=1 nothing turned off; sgpu_speed=N the 3D
 * core's speed (1: the lowest, 255 MHz, the default; 9: 950 MHz). sgpu_write=1: step 3 may turn the GPU clock
 * controller's register clock on (default: not). sgpu_fuses=1: step 2 reads the fuses (default: not).
 * sgpu_rails=1: step 5 has RPMh hold cx.lvl and mx.lvl at SVS and mxc.lvl at NOM, as the GPUCC's probe holds them
 * in Linux, and undo() gives them back (default: not asked for).
 * sgpu_gmu_xo=1: step 5 gives the GMU the crystal's 19.2 MHz instead of PLL 1. sgpu_stream1=N: what step 18 does
 * with the 3D core's second stream (LPAC's on an A750) -- 0 nothing, as the tablet's tree has it (the default);
 * 1 it goes through the core's own context, as the reference does on its phone; 2 an empty context of its own,
 * to see what it asks for. sgpu_dcvs=1, sgpu_counters=1 and the gpu_* boot-args: "the GPU kept on" below.
 * gpu=1: steps 1 to 21 without a pause, and the GPU kept on for the system to draw with, through the service
 * HakiosGPU (iokit/Kernel/BoardGPU.cpp), as board/adreno.c does for the A660 family with the same boot-arg. On
 * this tablet board/adreno.c steps aside (hakios_adreno_init()), and gpu=1 is this driver's. On this tablet it goes
 * with sgpu_write=1 and sgpu_rails=1, as the ladder's runs have them: the boot loader leaves
 * gcc_qmip_gpu_ahb_clk off, and without sgpu_write=1 step 3 stops there (run 174; run 175 with them: the GPU stays on).
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/board/input.h>
#include <sys/systm.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>  /* xnu-12377: the KMA flags and kmem_alloc moved to the internal header */

#include "board.h"
#include "cache.h"
#include "cmd_db.h"
#include "kernel.h"
#include "log.h"
#include "scm.h"
#include "smmu.h"
#include "time.h"

/* Into the loader's log as it is written, as well as the kernel's: a run that resets leaves that much. */
HAKIOS_DEFINE_SAY(true)
#define printf say

/* One access is one plain load or store of a general register: board/mmio.h says why. */
#define HAKIOS_MMIO_EXACT
#include "mmio.h"
#include "rpmh.h"                   /* hakios_rpmh_send_rsc(): the rails, as the GPUCC's probe votes them (after mmio.h: it reads the sequencer) */

static uint32_t step, newest_step, pause_ms = 1500;    /* boot-arg sgpu_pause=MS */
static uint32_t first_new_step;         /* boot-arg sgpu_new=K: steps K to N are all new (default: N alone) */

/* A step not yet seen to work: its accesses are said before they are made, with a pause. */
static bool
fresh(void)
{
	return step >= first_new_step && step <= newest_step;
}

/*
 * The bus-hang watch of board/adreno.c (hakios_mmio_watch): every read and write of get() and put() is watched
 * from another core there, and one that has not come back in 300 ms is said in the log ("adreno: THE BUS HUNG"),
 * where the host's run sees it and has the loader restart the tablet at once. (PHYS 0) says the access is back.
 */
extern void hakios_mmio_watch(const char *name, uint32_t phys);

/* ---- register access ----------------------------------------------------------------------------------- */

static uint32_t __attribute__((noinline))
rd8(vm_offset_t address)
{
	uint32_t value;

	__asm__ volatile ("ldrb %w0, [%1]" : "=r" (value) : "r" (address) : "memory");
	return value;
}

struct block {
	const char *name;
	uint32_t phys, size;
	vm_offset_t base;
};

static void
need(struct block *b)
{
	if (b->base == 0) {
		printf("adreno7: %s is at %#x\n", b->name, b->phys);
		b->base = ml_io_map(b->phys, b->size);
	}
}

/* Time for the loader to note what has just been said, where it is not yet known to be harmless. */
static void
hold(void)
{
	if (fresh() && pause_ms) {
		sleep_ms(pause_ms);
	}
}

static void
announce(const char *what)
{
	printf("adreno7: step %u: %s\n", step, what);
	hold();
}

/*
 * Before the first access of a step to a block: what makes it safe now -- which clock runs or which power is on,
 * or that nothing of the GPU's is needed for it -- said in the log, and held for as any new access is.
 */
static void
safe(struct block *b, const char *why)
{
	printf("adreno7: step %u: about to read %s (%#x): safe because %s\n", step, b->name, b->phys, why);
	hold();
}

static uint32_t
get(struct block *b, const char *name, uint32_t offset)
{
	uint32_t value;

	need(b);
	if (fresh()) {
		printf("adreno7: %u: about to read %s %s at %#x\n", step, b->name, name, b->phys + offset);
		hold();
	}
	hakios_mmio_watch(name, b->phys + offset);
	value = rd(b->base + offset);
	hakios_mmio_watch(NULL, 0);
	printf("adreno7: %u: %s %s (%#x) = %#x\n", step, b->name, name, b->phys + offset, value);
	return value;
}

/* The next of a row of registers of a kind whose first was just read without harm: no note, no pause. */
static uint32_t
peek(struct block *b, uint32_t offset)
{
	uint32_t value;

	need(b);
	hakios_mmio_watch("a register of the same block", b->phys + offset);
	value = rd(b->base + offset);
	hakios_mmio_watch(NULL, 0);
	return value;
}

static uint32_t
get8(struct block *b, const char *name, uint32_t offset)
{
	uint32_t value;

	need(b);
	if (fresh()) {
		printf("adreno7: %u: about to read %s %s at %#x (a byte)\n", step, b->name, name, b->phys + offset);
		hold();
	}
	value = rd8(b->base + offset);
	printf("adreno7: %u: %s %s (%#x) = %#x\n", step, b->name, name, b->phys + offset, value);
	return value;
}

static void
put(struct block *b, const char *name, uint32_t offset, uint32_t value)
{
	need(b);
	printf("adreno7: %u: about to write %s %s at %#x: %#x\n", step, b->name, name, b->phys + offset, value);
	hold();
	hakios_mmio_watch(name, b->phys + offset);
	wr(b->base + offset, value);
	hakios_mmio_watch(NULL, 0);
}

/* ---- step 1: the clocks from outside, and RPMh's names ------------------------------------------------ */

/*
 * The global clock controller (dt: clock-controller@100000, qcom,cliffs-gcc); where it is, the SoC file's
 * clocks { }. Its registers answer always. The GPU's clocks in it, by the names Linux's gcc-cliffs.c gives
 * them and as the GPU's and the GMU's nodes name them ("memnoc", "snoc", "ahb", "axi").
 */
static struct block gcc = { "gcc", 0, 0x80000 };                         /* soc: clocks { } gcc (given at init); what is read is below 0x80000 */
#define GCC_PLL_VOTE            0x52000         /* gcc-cliffs.c, gcc_gpu_gpll0_clk_src: ".enable_reg = 0x52000, .enable_mask = BIT(15)"; gcc_gpu_gpll0_div_clk_src: "BIT(16)" of the same */
#define GCC_GPU_QMIP_AHB_CBCR   0x71008         /* gcc-cliffs.c, gcc_qmip_gpu_ahb_clk: ".halt_reg = 0x71008, .halt_check = BRANCH_HALT_VOTED, .hwcg_reg = 0x71008, .hwcg_bit = 1". There is no gcc_gpu_cfg_ahb_clk on cliffs (SM8650's 0x71004): gcc-cliffs.c registers none */
#define GCC_GPU_MEMNOC_GFX_CBCR 0x71010         /* gcc-cliffs.c, gcc_gpu_memnoc_gfx_clk: ".halt_reg = 0x71010, .halt_check = BRANCH_HALT_VOTED, .hwcg_reg = 0x71010, .hwcg_bit = 1" */
#define GCC_GPU_SNOC_DVM_GFX_CBCR 0x71018       /* gcc-cliffs.c, gcc_gpu_snoc_dvm_gfx_clk: ".halt_reg = 0x71018, .halt_check = BRANCH_HALT_DELAY" */
#define GCC_DDRSS_GPU_AXI_CBCR  0x7115c         /* gcc-cliffs.c, gcc_ddrss_gpu_axi_clk (the GMU's "axi"): ".halt_reg = 0x7115c, .halt_check = BRANCH_HALT_SKIP, .hwcg_reg = 0x7115c, .hwcg_bit = 1" */
#define GCC_GPU_BCR             0x71000         /* gcc-cliffs.c: "[GCC_GPU_BCR] = { 0x71000 }": the GPU's reset, looked at and never written */
#define CBCR_ENABLE             (1u << 0)       /* clk-branch.h: CBCR_CLOCK_ENABLE BIT(0) */
#define CBCR_HW_CTL             (1u << 1)       /* the branch's hwcg_bit: clk-branch.c clk_branch_wait(), "Skip checking halt bit ... the clock is in hardware gated mode" */
#define CBCR_OFF                (1u << 31)      /* clk-branch.h: CBCR_CLK_OFF BIT(31) */
#define CBCR_NOC_FSM            (0x7u << 28)    /* clk-branch.h: CBCR_NOC_FSM_STATUS GENMASK(30, 28) */
#define CBCR_FSM_ON             (0x2u << 28)    /* clk-branch.h: FSM_STATUS_ON BIT(1): the interconnect's own word that the clock runs */

/* the command database (dt: reserved-memory aop_cmd_db_region@81c60000, 0x20000 long; the SoC file's rpmh { };
 * Linux cmd-db.c) */
#define CMD_DB_PHYS             (hakios_board()->rpmh.cmd_db)
#define CMD_DB_SIZE             (hakios_board()->rpmh.cmd_db_size)
static struct block cmd_db_block = { "the command database", 0, 0 };
static const struct cmd_db_header *cmd_db;

/* Where RPMh has a resource (0: nowhere) and, for a rail, the levels it knows (the GMU is told levels by position). */
static uint32_t
rpmh_resource(const char *name, uint16_t *levels, unsigned *level_count)
{
	/* (either of the last two may be NULL -- show_rpmh_bus() asks for a bus clock manager's address alone: run 114
	 * wrote through the NULL one and the kernel stopped in a data abort, rpmh_resource + 0x40) */
	if (cmd_db == NULL) {
		cmd_db = (const struct cmd_db_header *)ml_io_map_wcomb(CMD_DB_PHYS, CMD_DB_SIZE);       /* memory, not registers */
	}
	return hakios_cmd_db_levels(cmd_db, CMD_DB_SIZE, name, levels, 16, level_count);
}

/*
 * ---- the rails, as Linux's GPUCC driver holds them ---------------------------------------------------------------------
 *
 * gpucc-cliffs.c gpu_cc_cliffs_probe(): clk_regulator_init() takes the three supplies its node names (the
 * tablet's tree: vdd_cx-supply, vdd_mx-supply, vdd_mxc-supply) and clk_vdd_proxy_vote() keeps each at its class's
 * last level (vdd-class.c: "vdd_class->num_levels - 1") until every clock has been handed to its consumer
 * (gpu_cc_cliffs_sync_state()): DEFINE_VDD_REGULATORS(vdd_cx, VDD_LOW + 1, ...) and vdd_mx the same, so VDD_LOW;
 * vdd_mxc, VDD_NOMINAL + 1: VDD_NOMINAL. vdd-level.h: VDD_LOW is RPMH_REGULATOR_LEVEL_SVS (128), VDD_NOMINAL
 * RPMH_REGULATOR_LEVEL_NOM (256). A rail is an ARC resource of RPMh's ("cx.lvl"): what is written for it is the
 * place of the level in the list RPMh has for it (qcom-rpmh-regulator-uke.c: "hlvl" sent, "vlvl" shown; the
 * Wi-Fi DSP's rails are written so too: board/wifi.c rails()), here through the sequencer's first slot set.
 *
 * Boot-arg sgpu_rails=1: step 5 asks for them before its clocks, and undo() gives them back at the end. The
 * tablet's own start does not hold them (runs 119 and 122: gpu_cc_ahb_clk's enable bit does not stay written;
 * the nodes' clocks came up all the same, and the GMU answered in run 123).
 */
static struct block rsc = { "rsc", 0, 0x10000 };          /* the SoC file's rpmh { rsc }: the sequencer */
static bool rails_voted;
static uint32_t rails_address[3], rails_at[3];
#define RAIL_SVS                128u            /* RPMH_REGULATOR_LEVEL_SVS */
#define RAIL_NOM                256u            /* RPMH_REGULATOR_LEVEL_NOM */

static bool
rails(uint32_t cx, uint32_t mx, uint32_t mxc)
{
	static const char *const names[3] = { "cx.lvl", "mx.lvl", "mxc.lvl" };
	const uint32_t wanted[3] = { cx, mx, mxc };
	const char *problem;
	char text[200];
	int at = 0;

	for (unsigned r = 0; r < 3; r++) {
		uint16_t levels[16];
		unsigned count;
		uint32_t address = rpmh_resource(names[r], levels, &count);
		int position = -1;

		for (unsigned l = 0; l < count && position < 0; l++) {
			if (levels[l] >= wanted[r]) {
				position = (int)l;  /* the first of RPMh's levels that is the one wanted or above */
			}
		}
		if (address == 0 || position < 0) {
			printf("adreno7: %u: RPMh has no level %u for %s (it has %u levels): the rails are not asked for\n", step, wanted[r],
			    names[r], count);
			return false;
		}
		rails_address[r] = address;
		rails_at[r] = (uint32_t)position;
		at += snprintf(text + at, sizeof(text) - (size_t)at, "%s%s (%#x) = %u", r != 0 ? ", " : "", names[r], address, rails_at[r]);
	}
	if (rsc.phys == 0) {
		printf("adreno7: %u: the board's files do not say where RPMh's sequencer is (rpmh { rsc }): the rails are not asked for\n", step);
		return false;
	}
	need(&rsc);
	printf("adreno7: %u: about to ask RPMh, through the sequencer's first slot set, for %s (%s)\n", step, text, cx != 0 ?
	    "the places of SVS, SVS and NOM in RPMh's lists: the levels the GPUCC's probe holds" : "given back");
	hold();
	hakios_rpmh_lock();                        /* (the slot set is one for all its users: board/rpmh.h) */
	problem = hakios_rpmh_send_rsc(rsc.base, hakios_board()->rpmh.tcs_offset, rails_address, rails_at, 3);
	hakios_rpmh_unlock();
	if (problem != NULL) {
		printf("adreno7: %u: RPMh has not done it: %s\n", step, problem);
		return false;
	}
	printf("adreno7: %u: RPMh says done\n", step);
	return true;
}

static void
show_rpmh_resource(const char *name, const char *what)
{
	uint16_t level[16];
	unsigned count;
	uint32_t address = rpmh_resource(name, level, &count);
	char levels[160];
	int at = 0;

	if (address == 0) {
		printf("adreno7: %u: RPMh has no \"%s\" (%s)\n", step, name, what);
		return;
	}
	levels[0] = 0;
	for (unsigned l = 0; l < count && at < (int)sizeof(levels) - 8; l++) {
		at += snprintf(levels + at, sizeof(levels) - (size_t)at, " %u", level[l]);
	}
	printf("adreno7: %u: RPMh has \"%s\" (%s) at %#x; levels:%s\n", step, name, what, address, levels);
}

/* A bus clock manager ("BCM"), which has no levels: only where RPMh has it. */
static void
show_rpmh_bus(const char *name, const char *what)
{
	uint32_t address = rpmh_resource(name, NULL, NULL);

	if (address == 0) {
		printf("adreno7: %u: RPMh has no \"%s\" (%s)\n", step, name, what);
	} else {
		printf("adreno7: %u: RPMh has \"%s\" (%s) at %#x\n", step, name, what, address);
	}
}

static bool
step_outside(void)
{
	announce("read the GPU's clocks in the global clock controller (step 1 writes nothing)");
	safe(&gcc, "GCC's registers answer always: Linux's clock drivers read a clock's control register to learn its state "
	    "before anything of theirs is enabled (clk-branch.c, clk_is_enabled_regmap), and this kernel's touch screen driver "
	    "votes in this controller on this tablet");
	get(&gcc, "pll votes", GCC_PLL_VOTE);
	get(&gcc, "qmip_gpu_ahb", GCC_GPU_QMIP_AHB_CBCR);
	get(&gcc, "gpu_memnoc_gfx", GCC_GPU_MEMNOC_GFX_CBCR);
	get(&gcc, "gpu_snoc_dvm_gfx", GCC_GPU_SNOC_DVM_GFX_CBCR);
	get(&gcc, "ddrss_gpu_axi", GCC_DDRSS_GPU_AXI_CBCR);
	get(&gcc, "gpu_bcr", GCC_GPU_BCR);

	announce("look up the GPU's supply rails and bus clock managers in the boot loader's list of RPMh resources (the command database)");
	safe(&cmd_db_block, "it is memory the boot loader left, not registers: this kernel's RPMh lookups (board/cmd_db.h) read it on this tablet");
	show_rpmh_resource("gfx.lvl", "the 3D core's own rail");
	show_rpmh_resource("cx.lvl", "the CX half, shared with most of the SoC");
	show_rpmh_resource("mx.lvl", "memories");
	show_rpmh_resource("mxc.lvl", "memories of the CX side");
	show_rpmh_resource("gmxc.lvl", "the GPU's memories, on the SoCs that have it: a6xx_gmu_rpmh_votes_init prefers it as the second rail of the 3D core's votes");
	show_rpmh_resource("ebi.lvl", "the memory bus");
	show_rpmh_bus("SH0", "a bus clock manager of the 3D core's table (a7xx_catalog.c: .bcms)");
	show_rpmh_bus("MC0", "a bus clock manager of the 3D core's table (a7xx_catalog.c: .bcms)");
	show_rpmh_bus("ACV", "a bus clock manager of the 3D core's table (a7xx_catalog.c: .bcms)");
	show_rpmh_bus("CN0", "the bus clock manager of the CX side's votes (a6xx_hfi.c: a740_build_bw_table, \"used on all targets\")");
	return true;
}

/* ---- step 2: the fuse --------------------------------------------------------------------------------- */

/*
 * dt: qfprom@221c8000, 0x1000 long (qcom,cliffs-qfprom). No cell of it is named for this GPU in the tablet's
 * tree, and Linux's catalog entry for 0x43030b00 has no .speedbins (a7xx_catalog.c:455-491): one table of
 * speeds, and the speed bin is 0. Nothing is read unless sgpu_fuses=1 asks for a look at the first 0x100 bytes,
 * for nothing in Linux's tree says which clock this block needs (Android's kernel has 0x221c8000-0x221c8fff
 * mapped, its /proc/iomem), and a register of a block without its clock does not answer.
 */
static struct block qfprom = { "qfprom", 0x221c8000, 0x1000 };
#define QFPROM_LOOKED_AT         0x100           /* with sgpu_fuses=1: the first so many bytes, a word at a time */

static uint32_t speed_bin;
static uint32_t fuses_asked;                      /* boot-arg sgpu_fuses=1 */

static bool
step_fuses(void)
{
	announce("the speed bin: this GPU has no speed-bin cell in the tablet's tree, and none in Linux's catalog: bin 0");
	speed_bin = 0;
	if (!fuses_asked) {
		printf("adreno7: %u: speed bin %u: nothing read (sgpu_fuses=1 reads the first %#x bytes of the fuses at %#x)\n", step,
		    speed_bin, QFPROM_LOOKED_AT, qfprom.phys);
		return true;
	}
	safe(&qfprom, "the fuses are not the GPU's: no clock or power of the GPU block is needed -- but nothing in Linux's tree "
	    "says which clock this block needs, and sgpu_fuses=1 asked for the look: one word at a time, each said before it is read");
	for (uint32_t at = 0; at < QFPROM_LOOKED_AT; at += 4) {
		get(&qfprom, "fuse word", at);
	}
	printf("adreno7: %u: speed bin %u: a look, not a bin (the tree names no speed-bin cell for this GPU)\n", step, speed_bin);
	return true;
}

/* ---- step 3: the GPU's clock controller ----------------------------------------------------------------- */

/*
 * dt: clock-controller@3d90000 "qcom,cliffs-gpucc", 0xa000 long (Linux's regmap ends at 0x9988); offsets:
 * gpucc-cliffs.c. (The stock tree's qcom,gdsc@3d99108 and syscon@3d99168 nodes carry pineapple's names; their
 * reg, 0x3d9908c and 0x3d990a0, is this controller's CX switch and its hardware-control register.)
 */
static struct block gpucc = { "gpucc", 0x03d90000, 0xa000 };
/*
 * The two PLLs are Lucid OLE (gpucc-cliffs.c: clk_alpha_pll_regs[CLK_ALPHA_PLL_TYPE_LUCID_OLE], used by
 * clk_alpha_pll_lucid_evo_ops): from each PLL's first register, MODE +0x0, then OPMODE +0x4, STATE +0x8,
 * STATUS +0xc, L +0x10, ALPHA +0x14, USER_CTL +0x18, USER_CTL_U +0x1c, CONFIG_CTL +0x20, ... (clk-alpha-pll.c).
 */
#define PLL_OPMODE              0x0004
#define PLL_L_VAL               0x0010
#define PLL_ALPHA_VAL           0x0014
#define PLL_USER_CTL            0x0018
#define PLL_CONFIG_CTL          0x0020
#define PLL_CONFIG_CTL_U        0x0024
#define PLL_CONFIG_CTL_U1       0x0028
#define PLL_TEST_CTL            0x002c
#define PLL_TEST_CTL_U          0x0030
#define PLL_TEST_CTL_U1         0x0034
#define PLL_TEST_CTL_U2         0x0038
#define GPUCC_PLL0_MODE         0x0000          /* gpu_cc_pll0, "510MHz Configuration": gpucc-cliffs.c ".offset = 0x0, .l = 0x1a, .alpha = 0x9000" */
#define GPUCC_PLL1_MODE         0x1000          /* gpu_cc_pll1, "440MHz Configuration": gpucc-cliffs.c ".offset = 0x1000, .l = 0x16, .alpha = 0xeaaa" */
#define GPUCC_HLOS1_VOTE_GPU_SMMU_CBCR 0x7000   /* gpu_cc_hlos1_vote_gpu_smmu_clk: gpucc-cliffs.c ".halt_reg = 0x7000, .halt_check = BRANCH_HALT_VOTED" */
#define GPUCC_CX_ACCU_SHIFT_CBCR 0x9108         /* gpu_cc_cx_accu_shift_clk: ".halt_reg = 0x9108, .halt_check = BRANCH_HALT_VOTED" */
#define GPUCC_CX_FF_CBCR        0x90f8          /* gpu_cc_cx_ff_clk: ".halt_reg = 0x90f8, .halt_check = BRANCH_HALT" */
#define GPUCC_FREQ_MEASURE_CBCR 0x9008          /* gpu_cc_freq_measure_clk: ".halt_reg = 0x9008, .halt_check = BRANCH_HALT" */
#define GPUCC_GX_GDSCR          0x9034          /* the 3D core's power switch, the GMU's to operate: gpucc-cliffs.c "static struct gdsc gpu_cc_gx_gdsc = { .gdscr = 0x9034, .clamp_io_ctrl = 0x9504" (.power_on = gdsc_gx_do_nothing_enable) */
#define GPUCC_CX_GDSCR          0x908c          /* the CX half's power switch: gpucc-cliffs.c "static struct gdsc gpu_cc_cx_gdsc = { .gdscr = 0x908c, .gds_hw_ctrl = 0x90a0, .clk_dis_wait_val = 8" (.flags = RETAIN_FF_ENABLE | VOTABLE) */
#define GPUCC_CX_GDS_HW_CTRL    0x90a0          /* ... its gds_hw_ctrl: bit 31, the switch's state as its hardware controller has it */
#define GPUCC_AHB_CBCR          0x90c8          /* gpu_cc_ahb_clk, the register bus inside the GPU block: ".halt_reg = 0x90c8, .halt_check = BRANCH_HALT_DELAY" (its parent: gpu_cc_hub_clk_src) */
#define GPUCC_SLEEP_CBCR        0x90dc          /* gpu_cc_sleep_clk: ".halt_reg = 0x90dc, .halt_check = BRANCH_HALT_VOTED" */
#define GPUCC_CX_GMU_CBCR       0x90e4          /* gpu_cc_cx_gmu_clk, the GMU: ".halt_reg = 0x90e4, .halt_check = BRANCH_HALT_VOTED" (its parent: gpu_cc_gmu_clk_src) */
#define GPUCC_CXO_CBCR          0x90f0          /* gpu_cc_cxo_clk, the crystal for the GMU's timers: ".halt_reg = 0x90f0, .halt_check = BRANCH_HALT" */
#define GPUCC_HUB_CX_INT_CBCR   0x90f4          /* gpu_cc_hub_cx_int_clk, the GMU's "hub": ".halt_reg = 0x90f4, .halt_check = BRANCH_HALT_VOTED" */
#define GPUCC_MEMNOC_GFX_CBCR   0x90fc          /* gpu_cc_memnoc_gfx_clk: ".halt_reg = 0x90fc, .halt_check = BRANCH_HALT_VOTED" */
#define GPUCC_GMU_RCGR          0x9168          /* gpu_cc_gmu_clk_src: ".cmd_rcgr = 0x9168, .mnd_width = 0, .hid_width = 5": +0 command, +4 the source and divider (clk-rcg2.c: CFG_REG 0x4) */
#define GPUCC_HUB_AON_CBCR      0x9198          /* gpu_cc_hub_aon_clk: ".halt_reg = 0x9198, .halt_check = BRANCH_HALT" */
#define GPUCC_HUB_RCGR          0x919c          /* gpu_cc_hub_clk_src: ".cmd_rcgr = 0x919c, .mnd_width = 0, .hid_width = 5" */
#define GPUCC_FF_RCGR           0x91b8          /* gpu_cc_ff_clk_src: ".cmd_rcgr = 0x91b8" */
#define GPUCC_XO_RCGR           0x9010          /* gpu_cc_xo_clk_src: ".cmd_rcgr = 0x9010" (the crystal: every shared RCG's "safe source", 19.2 MHz) */

/* What step 3 turned on (boot-arg sgpu_write=1), for undo() to turn off again. */
static bool ahb_started;
static uint32_t write_asked;                     /* boot-arg sgpu_write=1: step 3 may write its one bit */

/* A branch clock's state as Linux judges it (clk-branch.c: clk_branch2_check_halt, clk_branch_wait). */
static bool
cbcr_runs(uint32_t cbcr)
{
	bool hardware_gated = (cbcr & CBCR_HW_CTL) != 0;         /* in hardware-gated mode Linux does not look at the OFF bit */
	bool fsm_on = (cbcr & CBCR_NOC_FSM) == CBCR_FSM_ON;

	return (cbcr & CBCR_ENABLE) != 0 && (hardware_gated || !(cbcr & CBCR_OFF) || fsm_on);
}

/* PLL 1 as step 3 found it, for undo() to give back after step 5 changed it. */
static struct {
	uint32_t mode, opmode, l, alpha, user_ctl;
} pll1_was;

static bool
step_gpucc(void)
{
	uint32_t ahb;

	announce("read the clock of the GPU clock controller's registers in GCC (gcc_qmip_gpu_ahb_clk): read-only, unless sgpu_write=1 finds it off");
	safe(&gcc, "GCC's registers answer always (step 1)");
	ahb = get(&gcc, "qmip_gpu_ahb", GCC_GPU_QMIP_AHB_CBCR);
	if (!cbcr_runs(ahb)) {
		printf("adreno7: %u: gcc_qmip_gpu_ahb_clk reads %#x: bit 0 (enable) %s, bit 1 (hardware gating) %s, bit 31 (off) %s\n",
		    step, ahb, ahb & CBCR_ENABLE ? "set" : "clear", ahb & CBCR_HW_CTL ? "set" : "clear", ahb & CBCR_OFF ? "set" : "clear");
		if (!write_asked) {
			printf("adreno7: %u: the GPU clock controller is not read behind a clock that is off -- a register of a block "
			    "without its clock does not answer, and the core that reads it waits for ever: stopping here. "
			    "sgpu_write=1 lets step 3 turn that clock on (one bit in GCC) and go on\n", step);
			return false;
		}
		/* the one write step 3 can make: gcc_qmip_gpu_ahb_clk on (clk_enable_regmap: the enable bit), as Linux enables a branch */
		ahb_started = true;
		put(&gcc, "qmip_gpu_ahb", GCC_GPU_QMIP_AHB_CBCR, ahb | CBCR_ENABLE);
		for (int i = 0; i < 1000 && !cbcr_runs(peek(&gcc, GCC_GPU_QMIP_AHB_CBCR)); i++) {
			sleep_us(100);
		}
		ahb = get(&gcc, "qmip_gpu_ahb", GCC_GPU_QMIP_AHB_CBCR);
		if (!cbcr_runs(ahb)) {
			printf("adreno7: %u: it stays off (%#x): the GPU's clock controller would not answer\n", step, ahb);
			return false;
		}
	}
	if (ahb & CBCR_OFF) {
		printf("adreno7: %u: under hardware control (%#x): it runs when the controller's registers are reached\n", step, ahb);
	}

	announce("read the GPU's clock controller as the boot loader left it: power switches, PLLs, clocks (the first access to the GPU's part of the SoC)");
	safe(&gpucc, ahb & CBCR_HW_CTL ? "gcc_qmip_gpu_ahb_clk is enabled and hardware-gated (the hardware runs it when the controller's registers are reached), and Linux's GPUCC driver for this SoC reads this controller at its probe (gpucc-cliffs.c: gpu_cc_cliffs_probe configures both PLLs) without a clock of the GCC's turned on for it" :
	    "gcc_qmip_gpu_ahb_clk is on (its OFF bit is clear), and Linux's GPUCC driver for this SoC reads this controller at its probe (gpucc-cliffs.c: gpu_cc_cliffs_probe configures both PLLs) without a clock of the GCC's turned on for it");
	get(&gpucc, "cx_gdscr", GPUCC_CX_GDSCR);
	get(&gpucc, "cx_gds_hw_ctrl", GPUCC_CX_GDS_HW_CTRL);
	get(&gpucc, "gx_gdscr", GPUCC_GX_GDSCR);
	get(&gpucc, "pll0 mode", GPUCC_PLL0_MODE);
	get(&gpucc, "pll0 opmode", GPUCC_PLL0_MODE + PLL_OPMODE);
	get(&gpucc, "pll0 L", GPUCC_PLL0_MODE + PLL_L_VAL);
	get(&gpucc, "pll0 alpha", GPUCC_PLL0_MODE + PLL_ALPHA_VAL);
	get(&gpucc, "pll1 mode", GPUCC_PLL1_MODE);
	get(&gpucc, "pll1 opmode", GPUCC_PLL1_MODE + PLL_OPMODE);
	get(&gpucc, "pll1 L", GPUCC_PLL1_MODE + PLL_L_VAL);
	get(&gpucc, "pll1 alpha", GPUCC_PLL1_MODE + PLL_ALPHA_VAL);
	get(&gpucc, "pll1 user ctl", GPUCC_PLL1_MODE + PLL_USER_CTL);
	get(&gpucc, "gmu_clk_src command", GPUCC_GMU_RCGR);
	get(&gpucc, "gmu_clk_src source", GPUCC_GMU_RCGR + 4);
	get(&gpucc, "hub_clk_src command", GPUCC_HUB_RCGR);
	get(&gpucc, "hub_clk_src source", GPUCC_HUB_RCGR + 4);
	get(&gpucc, "ff_clk_src command", GPUCC_FF_RCGR);
	get(&gpucc, "xo_clk_src source", GPUCC_XO_RCGR + 4);
	get(&gpucc, "cx_accu_shift", GPUCC_CX_ACCU_SHIFT_CBCR);
	get(&gpucc, "cx_ff", GPUCC_CX_FF_CBCR);
	get(&gpucc, "freq_measure", GPUCC_FREQ_MEASURE_CBCR);
	get(&gpucc, "ahb", GPUCC_AHB_CBCR);
	get(&gpucc, "sleep", GPUCC_SLEEP_CBCR);
	get(&gpucc, "cx_gmu", GPUCC_CX_GMU_CBCR);
	get(&gpucc, "cxo", GPUCC_CXO_CBCR);
	get(&gpucc, "hub_cx_int", GPUCC_HUB_CX_INT_CBCR);
	get(&gpucc, "memnoc_gfx", GPUCC_MEMNOC_GFX_CBCR);
	get(&gpucc, "hub_aon", GPUCC_HUB_AON_CBCR);
	get(&gpucc, "smmu vote", GPUCC_HLOS1_VOTE_GPU_SMMU_CBCR);
	pll1_was.mode = rd(gpucc.base + GPUCC_PLL1_MODE);
	pll1_was.opmode = rd(gpucc.base + GPUCC_PLL1_MODE + PLL_OPMODE);
	pll1_was.l = rd(gpucc.base + GPUCC_PLL1_MODE + PLL_L_VAL);
	pll1_was.alpha = rd(gpucc.base + GPUCC_PLL1_MODE + PLL_ALPHA_VAL);
	pll1_was.user_ctl = rd(gpucc.base + GPUCC_PLL1_MODE + PLL_USER_CTL);
	return true;
}

/* ---- step 4: CX power --------------------------------------------------------------------------------- */

#define GDSC_SW_COLLAPSE        (1u << 0)       /* a power switch's control register, gdsc.c: "#define SW_COLLAPSE_MASK BIT(0)": off, by software */
#define GDSC_HW_CONTROL         (1u << 1)       /* gdsc.c: "#define HW_CONTROL_MASK BIT(1)": something else than software operates it */
#define GDSC_RETAIN_FF          (1u << 11)      /* gdsc.c: "#define GDSC_RETAIN_FF_ENABLE BIT(11)": keep the flip-flops' state through a collapse */
#define GDSC_POWER_ON           (1u << 31)      /* gdsc.c: "#define PWR_ON_MASK BIT(31)" */

/* What the steps turned on, for undo() to turn off again. */
static bool cx_started;
static uint32_t pll_votes_set;
static struct { struct block *block; const char *name; uint32_t cbcr; } clocks_started[16];
static unsigned clocks_started_count;
static uint32_t rcgs_forced[4], rcgs_set[4];
static unsigned rcgs_forced_count, rcgs_set_count;
static bool pll1_rated, pll1_started, pll1_was_on;      /* ... was running when step 3 read it */

static bool
cx_is_on(void)
{
	need(&gpucc);
	return (rd(gpucc.base + GPUCC_CX_GDSCR) | rd(gpucc.base + GPUCC_CX_GDS_HW_CTRL)) & GDSC_POWER_ON;
}

static bool stale_stop(void);

/*
 * As Linux's gdsc_enable() for gpu_cc_cx_gdsc (gpucc-cliffs.c: VOTABLE, RETAIN_FF_ENABLE, gds_hw_ctrl 0x90a0;
 * gdsc.c: clear the collapse bit, wait for the controller's status, 1 us, then gdsc_retain_ff_on): CX found on is
 * what a kernel before this one left that did not end in order (seen on the reference phone: one cut off in step
 * 20 by the loader's time limit, its GMU and 3D core still running): stale_stop() turns all of it off first.
 */
static bool
step_cx_power(void)
{
	uint32_t gdscr;

	announce("POWER: switch the CX half of the GPU block on (gpu_cc_cx_gdsc at 0x908c): clear the collapse bit of its power switch");
	safe(&gpucc, "the GPU clock controller's registers answered in step 3, behind gcc_qmip_gpu_ahb_clk");
	gdscr = get(&gpucc, "cx_gdscr", GPUCC_CX_GDSCR);
	get(&gpucc, "cx_gds_hw_ctrl", GPUCC_CX_GDS_HW_CTRL);
	if (cx_is_on()) {
		printf("adreno7: %u: CX is on already: an earlier kernel left the GPU block running; turning it off first\n", step);
		if (!stale_stop()) {
			return false;
		}
		gdscr = get(&gpucc, "cx_gdscr", GPUCC_CX_GDSCR);
	}
	if (gdscr & GDSC_HW_CONTROL) {
		printf("adreno7: %u: the switch is under hardware control: not ours to operate\n", step);
		return false;
	}
	put(&gpucc, "cx_gdscr", GPUCC_CX_GDSCR, gdscr & ~GDSC_SW_COLLAPSE);
	cx_started = true;
	for (int i = 0; i < 500 && !cx_is_on(); i++) {
		sleep_us(100);
	}
	gdscr = get(&gpucc, "cx_gdscr", GPUCC_CX_GDSCR);
	get(&gpucc, "cx_gds_hw_ctrl", GPUCC_CX_GDS_HW_CTRL);
	if (!cx_is_on()) {
		printf("adreno7: %u: CX does not come on\n", step);
		return false;
	}
	sleep_us(1);
	put(&gpucc, "cx_gdscr", GPUCC_CX_GDSCR, gdscr | GDSC_RETAIN_FF);
	printf("adreno7: %u: CX is on\n", step);
	if (get(&gpucc, "gx_gdscr", GPUCC_GX_GDSCR) & GDSC_POWER_ON) {
		printf("adreno7: %u: the 3D core has power already (left on by an earlier kernel?)\n", step);
	}
	return true;
}

/* ---- step 5: clocks, and the GMU's PLL -------------------------------------------------------------------- */

/*
 * What Linux enables for the GMU before its firmware starts (a6xx_gmu.c a6xx_gmu_resume, in this order):
 * a6xx_gmu_gxpd_get; clk_set_rate(gmu->core_clk, 220000000) -- "adreno_gpu->chip_id == 0x43030b00 ?
 * 220000000 : 200000000"; clk_set_rate(gmu->hub_clk, 200000000) for the a740 family; then
 * clk_bulk_prepare_enable of the GMU node's six clocks, "gmu", "cxo", "axi", "memnoc", "ahb", "hub" (dt), with
 * the GPU's own three ("memnoc", "snoc", "ahb") beside them (a6xx_gpu.c a6xx_pm_resume). The clock framework
 * enables each clock's parent before it, and parks a shared RCG on the crystal when it is disabled (clk-rcg2.c
 * clk_rcg2_shared_disable: "Parks shared RCGs on the safe source ... so that the clk can never get stuck on or
 * off"), which undo() does too before the PLL is stopped.
 */
#define GCC_PLL_VOTE_GPU        (1u << 15)      /* gcc_gpu_gpll0_clk_src, the GPU's tap of the 600 MHz GPLL0: gcc-cliffs.c ".enable_reg = 0x52000, .enable_mask = BIT(15)": what gpu_cc_hub_clk_src's 200 MHz runs from (gpucc-cliffs.c gpu_cc_parent_data_2 "gpll0_out_main") */
#define RCG_UPDATE              (1u << 0)       /* clk-rcg2.c: "#define CMD_UPDATE BIT(0)": take the new source and divider */
#define RCG_ROOT_EN             (1u << 1)       /* clk-rcg2.c: "#define CMD_ROOT_EN BIT(1)": keep the root on whatever its clocks say (clk_rcg2_shared_enable sets it "to safeguard against any update signal") */
#define RCG_CFG_MASK            0x371fu         /* clk-rcg2.c __clk_rcg2_configure_mnd: mask = BIT(hid_width = 5) - 1 | CFG_MODE_MASK (0x3 << 12) | CFG_SRC_SEL_MASK (0x7 << 8) */
#define RCG_GPLL0_DIV3          (5u << 8 | 5u)  /* gpu_cc_hub_clk_src at 200 MHz: gpucc-cliffs.c ftbl_gpu_cc_ff_clk_src (which hub_clk_src uses) "F(200000000, P_GPLL0_OUT_MAIN, 3, 0, 0)" -- with clk-rcg.h "F(f, s, h, m, n) { (f), (s), (2 * (h) - 1), ...": divider 2*3-1 = 5 -- and gpu_cc_parent_map_2 "{ P_GPLL0_OUT_MAIN, 5 }" */
#define RCG_PLL1_DIV2           (3u << 8 | 3u)  /* gpu_cc_gmu_clk_src at 220 MHz: gpucc-cliffs.c ftbl_gpu_cc_gmu_clk_src "F(220000000, P_GPU_CC_PLL1_OUT_MAIN, 2, 0, 0)" (divider 2*2-1 = 3) and gpu_cc_parent_map_1 "{ P_GPU_CC_PLL1_OUT_MAIN, 3 }" */
#define RCG_XO                  (0u << 8 | 1u)  /* ... its first row: "F(19200000, P_BI_TCXO, 1, 0, 0)" (divider 2*1-1 = 1), "{ P_BI_TCXO, 0 }" */
#define PLL_USER_CTL_U          0x001c          /* clk-alpha-pll.c, the Lucid OLE registers: [PLL_OFF_USER_CTL_U] = 0x1c */
/* gpu_cc_pll1, a Lucid OLE PLL (gpucc-cliffs.c: .ops = &clk_alpha_pll_lucid_evo_ops); words of clk-alpha-pll.c */
#define PLL_OUTCTRL             (1u << 0)       /* "# define PLL_OUTCTRL BIT(0)", of MODE */
#define PLL_RESET_N             (1u << 2)       /* "# define PLL_RESET_N BIT(2)", of MODE */
#define PLL_LATCH_INPUT         (1u << 14)      /* LUCID_5LPE_PLL_LATCH_INPUT BIT(14), of MODE: alpha_pll_lucid_5lpe_set_rate latches L and ALPHA with it */
#define PLL_ACK_LATCH           (1u << 13)      /* LUCID_5LPE_ALPHA_PLL_ACK_LATCH BIT(13) */
#define PLL_PCAL_NOT_DONE       (1u << 8)       /* LUCID_EVO_PCAL_NOT_DONE BIT(8), of MODE: the one-time calibration */
#define PLL_VOTE_RUN            (1u << 25)      /* LUCID_EVO_ENABLE_VOTE_RUN BIT(25), of USER_CTL: "If in FSM mode, just vote for it" */
#define PLL_LOCK_DET            (1u << 31)      /* PLL_LOCK_DET BIT(31), of MODE: wait_for_pll_enable_lock */
#define PLL_RUN                 0x1             /* "#define PLL_RUN 0x1", of OPMODE */
#define PLL_STANDBY             0x0             /* "#define PLL_STANDBY 0x0" */
#define PLL_OUT_MASK            0x7             /* "#define PLL_OUT_MASK 0x7", of USER_CTL: the outputs */
#define PLL_L_VAL_MASK          0xffffu         /* LUCID_EVO_PLL_L_VAL_MASK GENMASK(15, 0) */
#define PLL1_CAL_L_VAL          (0x44u << 16 | 0x44u << 24)  /* clk_lucid_ole_pll_configure: "lval |= TRION_PLL_CAL_VAL << LUCID_EVO_PLL_CAL_L_VAL_SHIFT" (16) and "<< LUCID_OLE_PLL_RINGOSC_CAL_L_VAL_SHIFT" (24), TRION_PLL_CAL_VAL 0x44 */
/* gpucc-cliffs.c: "440MHz Configuration", gpu_cc_pll1_config */
#define PLL1_L                  0x16            /* .l = 0x16 */
#define PLL1_ALPHA              0xeaaa          /* .alpha = 0xeaaa */
#define PLL1_CONFIG_CTL         0x20485699      /* .config_ctl_val */
#define PLL1_CONFIG_CTL_HI      0x00182261      /* .config_ctl_hi_val */
#define PLL1_CONFIG_CTL_HI1     0x82aa299c      /* .config_ctl_hi1_val */
#define PLL1_TEST_CTL_HI        0x00000003      /* .test_ctl_hi_val */
#define PLL1_TEST_CTL_HI1       0x00009000      /* .test_ctl_hi1_val */
#define PLL1_TEST_CTL_HI2       0x00000034      /* .test_ctl_hi2_val */
#define PLL1_USER_CTL_HI        0x00000005      /* .user_ctl_hi_val */
#define PLL1_LOCK_TRIES         1500            /* clk-alpha-pll.c wait_for_pll: 1500 reads a microsecond apart */

static uint32_t gmu_from_xo;                    /* boot-arg sgpu_gmu_xo=1: the crystal's 19.2 MHz row, no PLL touched */
static uint32_t rails_asked;                    /* boot-arg sgpu_rails=1: the rails held as the GPUCC's probe holds them */

/* A clock's source and divider. Its root is held on meanwhile (a "shared" RCG takes nothing while its root is off). */
static bool
rcg_set(const char *name, uint32_t rcgr, uint32_t cfg)
{
	uint32_t command = get(&gpucc, name, rcgr), was = get(&gpucc, name, rcgr + 4);

	put(&gpucc, name, rcgr, command | RCG_ROOT_EN);
	rcgs_forced[rcgs_forced_count++] = rcgr;
	rcgs_set[rcgs_set_count++] = rcgr;
	if ((was & RCG_CFG_MASK) != cfg) {
		put(&gpucc, name, rcgr + 4, (was & ~RCG_CFG_MASK) | cfg);
	}
	put(&gpucc, name, rcgr, command | RCG_ROOT_EN | RCG_UPDATE);
	for (int i = 0; i < 100 && (rd(gpucc.base + rcgr) & RCG_UPDATE); i++) {
		sleep_us(100);
	}
	if (get(&gpucc, name, rcgr) & RCG_UPDATE) {
		printf("adreno7: %u: %s does not take its new source\n", step, name);
		return false;
	}
	get(&gpucc, name, rcgr + 4);
	return true;
}

/* A shared RCG parked on the crystal, as Linux leaves one it has disabled (clk-rcg2.c clk_rcg2_shared_disable). */
static void
rcg_park(const char *name, uint32_t rcgr)
{
	uint32_t command = rd(gpucc.base + rcgr);

	wr(gpucc.base + rcgr, command | RCG_ROOT_EN);
	wr(gpucc.base + rcgr + 4, RCG_XO);
	wr(gpucc.base + rcgr, command | RCG_ROOT_EN | RCG_UPDATE);
	for (int i = 0; i < 100 && (rd(gpucc.base + rcgr) & RCG_UPDATE); i++) {
		sleep_us(100);
	}
	wr(gpucc.base + rcgr, command & ~RCG_ROOT_EN);
	printf("adreno7: %s parked on the crystal: command %#x, source %#x\n", name, rd(gpucc.base + rcgr),
	    rd(gpucc.base + rcgr + 4));
}

/*
 * A clock on, and seen running where its status can be believed (Linux, clk-branch.c: BRANCH_HALT and
 * BRANCH_HALT_VOTED are waited for; BRANCH_HALT_DELAY has no bit to look at, BRANCH_HALT_SKIP none to trust).
 */
static bool
clock_on(struct block *b, const char *name, uint32_t cbcr, bool must)
{
	uint32_t was = get(b, name, cbcr);

	if (!(was & CBCR_ENABLE)) {
		put(b, name, cbcr, was | CBCR_ENABLE);
		clocks_started[clocks_started_count].block = b;
		clocks_started[clocks_started_count].name = name;
		clocks_started[clocks_started_count++].cbcr = cbcr;
	}
	for (int i = 0; i < 100 && !cbcr_runs(peek(b, cbcr)); i++) {
		sleep_us(100);
	}
	if (!cbcr_runs(get(b, name, cbcr))) {
		printf("adreno7: %u: %s stays off (%#x)%s\n", step, name, rd(b->base + cbcr),
		    must ? "" : " (its status bit is not one to rely on: going on)");
		return !must;
	}
	return true;
}

/* PLL 1 running, as alpha_pll_lucid_evo_enable has it. */
static bool
pll1_enable(const char *what)
{
	uint32_t user_ctl = rd(gpucc.base + GPUCC_PLL1_MODE + PLL_USER_CTL);

	if (!pll1_started) {
		if (user_ctl & PLL_VOTE_RUN) {
			/* "If in FSM mode, just vote for it": clk_enable_regmap, the enable bit of MODE */
			put(&gpucc, what, GPUCC_PLL1_MODE, rd(gpucc.base + GPUCC_PLL1_MODE) | PLL_OUTCTRL);
		} else {
			if ((rd(gpucc.base + GPUCC_PLL1_MODE + PLL_OPMODE) & PLL_RUN) && (rd(gpucc.base + GPUCC_PLL1_MODE) & PLL_OUTCTRL)) {
				/* "Check if PLL is already enabled" */
				printf("adreno7: %u: PLL 1 runs already\n", step);
				pll1_started = true;
				return true;
			}
			put(&gpucc, what, GPUCC_PLL1_MODE, rd(gpucc.base + GPUCC_PLL1_MODE) | PLL_RESET_N);
			put(&gpucc, what, GPUCC_PLL1_MODE + PLL_OPMODE, PLL_RUN);
			pll1_started = true;
		}
	}
	for (int i = 0; i < PLL1_LOCK_TRIES && !(rd(gpucc.base + GPUCC_PLL1_MODE) & PLL_LOCK_DET); i++) {
		sleep_us(1);
	}
	if (!(get(&gpucc, what, GPUCC_PLL1_MODE) & PLL_LOCK_DET)) {
		printf("adreno7: %u: PLL 1 does not lock\n", step);
		return false;
	}
	if (!(rd(gpucc.base + GPUCC_PLL1_MODE + PLL_USER_CTL) & PLL_VOTE_RUN)) {
		/* "Enable the PLL outputs"; "Enable the global PLL outputs" */
		put(&gpucc, what, GPUCC_PLL1_MODE + PLL_USER_CTL, rd(gpucc.base + GPUCC_PLL1_MODE + PLL_USER_CTL) | PLL_OUT_MASK);
		put(&gpucc, what, GPUCC_PLL1_MODE, rd(gpucc.base + GPUCC_PLL1_MODE) | PLL_OUTCTRL);
	}
	return true;
}

/* PLL 1 stopped as Linux stops it (clk-alpha-pll.c _alpha_pll_lucid_evo_disable). */
static void
pll1_disable(const char *what)
{
	uint32_t user_ctl = rd(gpucc.base + GPUCC_PLL1_MODE + PLL_USER_CTL);

	if (!pll1_started) {
		return;
	}
	pll1_started = false;
	if (user_ctl & PLL_VOTE_RUN) {
		/* "If in FSM mode, just unvote it" */
		wr(gpucc.base + GPUCC_PLL1_MODE, rd(gpucc.base + GPUCC_PLL1_MODE) & ~PLL_OUTCTRL);
	} else {
		/* "Disable the global PLL output"; "Disable the PLL outputs"; "Place the PLL mode in STANDBY" */
		wr(gpucc.base + GPUCC_PLL1_MODE, rd(gpucc.base + GPUCC_PLL1_MODE) & ~PLL_OUTCTRL);
		wr(gpucc.base + GPUCC_PLL1_MODE + PLL_USER_CTL, user_ctl & ~PLL_OUT_MASK);
		wr(gpucc.base + GPUCC_PLL1_MODE + PLL_OPMODE, PLL_STANDBY);
	}
	printf("adreno7: %s stopped: mode %#x, opmode %#x\n", what, rd(gpucc.base + GPUCC_PLL1_MODE),
	    rd(gpucc.base + GPUCC_PLL1_MODE + PLL_OPMODE));
}

/* L and ALPHA of PLL 1, latched: __alpha_pll_trion_set_rate, as alpha_pll_lucid_5lpe_set_rate calls it. */
static bool
pll1_rate(uint32_t l, uint32_t alpha, const char *what)
{
	uint32_t mode;

	put(&gpucc, what, GPUCC_PLL1_MODE + PLL_L_VAL, (rd(gpucc.base + GPUCC_PLL1_MODE + PLL_L_VAL) & ~PLL_L_VAL_MASK) | (l & PLL_L_VAL_MASK));
	put(&gpucc, what, GPUCC_PLL1_MODE + PLL_ALPHA_VAL, alpha);
	mode = rd(gpucc.base + GPUCC_PLL1_MODE);
	if (!(mode & PLL_RESET_N)) {
		return true;                            /* "EVO/OLE latch values on reset exit; ACK is unavailable in reset." */
	}
	/* "Latch the PLL input" */
	put(&gpucc, what, GPUCC_PLL1_MODE, mode | PLL_LATCH_INPUT);
	sleep_us(1);
	if (!(get(&gpucc, what, GPUCC_PLL1_MODE) & PLL_ACK_LATCH)) {
		printf("adreno7: %u: \"Lucid PLL latch failed. Output may be unstable!\" (Linux's words, __alpha_pll_trion_set_rate)\n", step);
		return false;
	}
	/* "Return the latch input to 0" */
	put(&gpucc, what, GPUCC_PLL1_MODE, rd(gpucc.base + GPUCC_PLL1_MODE) & ~PLL_LATCH_INPUT);
	return true;
}

/*
 * gpu_cc_pll1 to 440 MHz and running, as Linux has it before the GMU's clock is enabled: the GPUCC's probe
 * configures it (gpucc-cliffs.c: clk_lucid_ole_pll_configure(&gpu_cc_pll1, regmap, &gpu_cc_pll1_config)); the
 * GMU's clock asks 220000000 of a source with CLK_SET_RATE_PARENT, which prepares the PLL (the one-time
 * calibration, alpha_pll_lucid_evo_prepare) and sets and latches L and ALPHA (alpha_pll_lucid_5lpe_set_rate);
 * and clk_bulk_prepare_enable enables it. 440 MHz is L 0x16 and ALPHA 0xeaaa of 19.2 MHz.
 */
static bool
pll1_for_gmu(void)
{
	uint32_t mode;

	pll1_was_on = (pll1_was.opmode & PLL_RUN) && (pll1_was.mode & PLL_OUTCTRL);
	announce("PLL: the GPU's PLL 1 to 440 MHz and running -- the GMU's 220 MHz is half of it (a6xx_gmu.c: clk_set_rate(gmu->core_clk, 220000000) for chip_id 0x43030b00)");
	mode = get(&gpucc, "pll1 mode", GPUCC_PLL1_MODE);
	if ((rd(gpucc.base + GPUCC_PLL1_MODE + PLL_OPMODE) & PLL_RUN) && (mode & PLL_OUTCTRL)) {
		printf("adreno7: %u: PLL 1 is enabled already (%#x): Linux's probe leaves its configuration alone then "
		    "(clk_lucid_ole_pll_configure: \"If the bootloader left the PLL enabled ...\"); only its rate is set\n", step, mode);
	} else {
		/* clk_lucid_ole_pll_configure: every word that is not zero (clk_alpha_pll_write_config) */
		put(&gpucc, "pll1 L", GPUCC_PLL1_MODE + PLL_L_VAL, PLL1_L | PLL1_CAL_L_VAL);
		put(&gpucc, "pll1 alpha", GPUCC_PLL1_MODE + PLL_ALPHA_VAL, PLL1_ALPHA);
		put(&gpucc, "pll1 config ctl", GPUCC_PLL1_MODE + PLL_CONFIG_CTL, PLL1_CONFIG_CTL);
		put(&gpucc, "pll1 config ctl hi", GPUCC_PLL1_MODE + PLL_CONFIG_CTL_U, PLL1_CONFIG_CTL_HI);
		put(&gpucc, "pll1 config ctl hi1", GPUCC_PLL1_MODE + PLL_CONFIG_CTL_U1, PLL1_CONFIG_CTL_HI1);
		put(&gpucc, "pll1 user ctl hi", GPUCC_PLL1_MODE + PLL_USER_CTL_U, PLL1_USER_CTL_HI);
		put(&gpucc, "pll1 test ctl hi", GPUCC_PLL1_MODE + PLL_TEST_CTL_U, PLL1_TEST_CTL_HI);
		put(&gpucc, "pll1 test ctl hi1", GPUCC_PLL1_MODE + PLL_TEST_CTL_U1, PLL1_TEST_CTL_HI1);
		put(&gpucc, "pll1 test ctl hi2", GPUCC_PLL1_MODE + PLL_TEST_CTL_U2, PLL1_TEST_CTL_HI2);
		/* "Disable PLL output"; "Set operation mode to STANDBY and de-assert the reset" */
		put(&gpucc, "pll1 mode", GPUCC_PLL1_MODE, mode & ~PLL_OUTCTRL);
		put(&gpucc, "pll1 opmode", GPUCC_PLL1_MODE + PLL_OPMODE, PLL_STANDBY);
		put(&gpucc, "pll1 mode", GPUCC_PLL1_MODE, (mode & ~PLL_OUTCTRL) | PLL_RESET_N);
	}
	/* the prepare before the rate: alpha_pll_lucid_evo_prepare, "Return early if calibration is not needed" */
	if (rd(gpucc.base + GPUCC_PLL1_MODE) & PLL_PCAL_NOT_DONE) {
		printf("adreno7: %u: PLL 1 was never calibrated (MODE bit 8): on and off once, as Linux's prepare does\n", step);
		if (!pll1_enable("pll1 mode (the calibration)")) {
			return false;
		}
		pll1_disable("PLL 1 (the calibration)");
	}
	/* the rate */
	pll1_rated = true;
	if (!pll1_rate(PLL1_L, PLL1_ALPHA, "pll1 mode")) {
		return false;
	}
	/* clk_bulk_prepare_enable */
	return pll1_enable("pll1 mode");
}

static bool
step_clocks(void)
{
	uint32_t votes;

	if (!cx_is_on()) {
		printf("adreno7: %u: CX is off: step 4\n", step);
		return false;
	}
	announce("CLOCKS: in the global clock controller, the GPU's tap of the 600 MHz PLL that the hub's clock runs from, "
	    "and the GPU's and the GMU's clocks there (\"axi\", \"memnoc\", \"snoc\": Linux enables them with the GMU)");
	if (rails_asked) {
		if (!rails(RAIL_SVS, RAIL_SVS, RAIL_NOM)) {
			return false;
		}
		rails_voted = true;
	} else {
		printf("adreno7: %u: no rail is voted here (sgpu_rails=1 asks for cx.lvl and mx.lvl at SVS and mxc.lvl at NOM, as the "
		    "GPUCC's probe holds them): the tablet's own start is taken to hold them\n", step);
	}
	safe(&gcc, "GCC's registers answer always (step 1)");
	votes = get(&gcc, "pll votes", GCC_PLL_VOTE);
	if (!(votes & GCC_PLL_VOTE_GPU)) {
		pll_votes_set = GCC_PLL_VOTE_GPU;
		put(&gcc, "pll votes", GCC_PLL_VOTE, votes | pll_votes_set);
		sleep_ms(1);
		get(&gcc, "pll votes", GCC_PLL_VOTE);
	}
	if (!clock_on(&gcc, "ddrss_gpu_axi", GCC_DDRSS_GPU_AXI_CBCR, false) ||
	    !clock_on(&gcc, "gpu_memnoc_gfx", GCC_GPU_MEMNOC_GFX_CBCR, true) ||
	    !clock_on(&gcc, "gpu_snoc_dvm_gfx", GCC_GPU_SNOC_DVM_GFX_CBCR, false)) {
		return false;
	}

	if (gmu_from_xo) {
		announce("CLOCKS: in the GPU's clock controller, the GMU's clock from the crystal (19.2 MHz: sgpu_gmu_xo=1) and the hub's at 200 MHz from GPLL0; no PLL is touched");
	} else if (!pll1_for_gmu()) {
		return false;
	}
	safe(&gpucc, "CX is on (step 4) and the GPU clock controller's registers answered in step 3");
	if (!rcg_set("gmu_clk_src", GPUCC_GMU_RCGR, gmu_from_xo ? RCG_XO : RCG_PLL1_DIV2) ||
	    !rcg_set("hub_clk_src", GPUCC_HUB_RCGR, RCG_GPLL0_DIV3)) {
		return false;
	}

	announce("CLOCKS: in the GPU's clock controller, the clocks of the GMU, the hub, the register bus and the SMMU on");
	if (!clock_on(&gpucc, "cxo", GPUCC_CXO_CBCR, true) || !clock_on(&gpucc, "ahb", GPUCC_AHB_CBCR, false) ||
	    !clock_on(&gpucc, "hub_cx_int", GPUCC_HUB_CX_INT_CBCR, true) || !clock_on(&gpucc, "cx_gmu", GPUCC_CX_GMU_CBCR, true) ||
	    !clock_on(&gpucc, "smmu vote", GPUCC_HLOS1_VOTE_GPU_SMMU_CBCR, true)) {
		return false;
	}
	/*
	 * Asked for by no node of the tablet's tree, so not turned on here (run 119 stopped on the first of them:
	 * its OFF bit does not clear, and Linux would have waited 200 us and given up): gpu_cc_memnoc_gfx_clk --
	 * the "memnoc" of the GMU's, the GPU's and the SMMU's nodes is GCC_GPU_MEMNOC_GFX_CLK -- and
	 * gpu_cc_hub_aon_clk, on since the tablet's start. Read for the record.
	 */
	get(&gpucc, "memnoc_gfx (no node asks for it)", GPUCC_MEMNOC_GFX_CBCR);
	get(&gpucc, "hub_aon (no node asks for it)", GPUCC_HUB_AON_CBCR);
	/* the roots now follow their clocks again */
	for (unsigned i = 0; i < rcgs_forced_count; i++) {
		put(&gpucc, "rcg command", rcgs_forced[i], rd(gpucc.base + rcgs_forced[i]) & ~RCG_ROOT_EN);
	}
	rcgs_forced_count = 0;
	printf("adreno7: %u: the GMU's clocks run%s\n", step, gmu_from_xo ? " (the GMU's at 19.2 MHz from the crystal)" :
	    " (the GMU's at 220 MHz from PLL 1 at 440 MHz, the hub's at 200 MHz from GPLL0)");
	return true;
}

/* ---- step 6: the first words from the GPU block ------------------------------------------------------- */

/*
 * dt: qcom,gmu@3d69000 "gmu" at 0x3d68000, 0x37000 long. The offsets in Linux's a6xx_gmu.xml are words from
 * the GPU's start (0x3d00000), the same on every a6xx and a7xx; the database's line with each.
 */
static struct block gmu = { "gmu", 0x03d68000, 0x37000 };
#define GMU_WORD(n)             (4u * (n) - 0x68000u)
#define GMU_CM3_SYSRESET        GMU_WORD(0x1f800)       /* a6xx_gmu.xml:64 GMU_CM3_SYSRESET: 1, the GMU's processor held in reset */
#define GMU_CM3_BOOT_CONFIG     GMU_WORD(0x1f801)       /* :65 GMU_CM3_BOOT_CONFIG */
#define GMU_CM3_FW_INIT_RESULT  GMU_WORD(0x1f81c)       /* :67 GMU_CM3_FW_INIT_RESULT: what started firmware says */
#define GMU_CM3_CFG             GMU_WORD(0x1f82d)       /* :68 GMU_CM3_CFG */
#define GMU_ALWAYS_ON_COUNTER_L GMU_WORD(0x1f888)       /* :146 GMU_ALWAYS_ON_COUNTER_L (A6XX-A7XX): counts the 19.2 MHz crystal; the counter Linux reads for this GPU (a6xx_gpu.c a6xx_gmu_get_timestamp: GMU_CX_AO_COUNTER is the a750 family's) */
#define GMU_ALWAYS_ON_COUNTER_H GMU_WORD(0x1f889)       /* :148 GMU_ALWAYS_ON_COUNTER_H */
#define GMU_CX_AO_COUNTER_L     GMU_WORD(0x1f880)       /* :144 GMU_CX_AO_COUNTER_L (A7XX): the a750 family's own, read here for the record */
#define GMU_CX_AO_COUNTER_H     GMU_WORD(0x1f881)       /* :145 GMU_CX_AO_COUNTER_H */
#define GMU_SPTPRAC_PWR_CLK_STATUS GMU_WORD(0x1f8d0)    /* :108 GMU_SPTPRAC_PWR_CLK_STATUS (A7XX): the 3D core's power and clock, as the GMU sees them */
#define GMU_HFI_CTRL_STATUS     GMU_WORD(0x1f980)       /* :154 GMU_HFI_CTRL_STATUS */
#define GMU_HFI_VERSION_INFO    GMU_WORD(0x1f981)       /* :155 GMU_HFI_VERSION_INFO */
#define GMU_GENERAL_0           GMU_WORD(0x1f9c5)       /* :179 GMU_GENERAL_0 */
#define GMU_GENERAL_7           GMU_WORD(0x1f9cc)       /* :182 GMU_GENERAL_7 */
#define GMU_AO_HOST_INTERRUPT_STATUS GMU_WORD(0x23b05)  /* :213 GMU_AO_HOST_INTERRUPT_STATUS */
#define GMU_RSCC_CONTROL_ACK    GMU_WORD(0x23b08)       /* :236 GMU_RSCC_CONTROL_ACK */
#define GMU_AHB_FENCE_STATUS    GMU_WORD(0x23b13)       /* :231 GMU_AHB_FENCE_STATUS */

/* the GPU's bus interface: words 0x3c00 on of the 3D core's registers, but in the CX half (a6xx.xml) */
static struct block gbif = { "gbif", 0x03d00000 + 4 * 0x3c00, 0x1000 };
#define GBIF_SCACHE_CNTL0       (4 * 0x01)     /* a6xx.xml:1273 GBIF_SCACHE_CNTL0 */
#define GBIF_QSB_SIDE0          (4 * 0x03)     /* :1275 GBIF_QSB_SIDE0 */
#define GBIF_HALT               (4 * 0x45)     /* :1279 GBIF_HALT */
#define GBIF_HALT_ACK           (4 * 0x46)     /* :1280 GBIF_HALT_ACK */

/* dt: qcom,gmu "rscc" at 0x3d50000, 0x10000 long: the GMU's command slots to RPMh (a6xx_gmu.xml, its RSCC registers) */
static struct block rscc = { "rscc", 0x03d50000, 0x10000 };
#define RSCC_RSC_STATUS0_DRV0   (4 * 0x004)    /* a6xx_gmu.xml:244 GPU_RSCC_RSC_STATUS0_DRV0 */
#define RSCC_PDC_SEQ_START_ADDR (4 * 0x008)    /* :245 RSCC_PDC_SEQ_START_ADDR */
#define RSCC_PDC_MATCH_VALUE_LO (4 * 0x009)    /* :246 */
#define RSCC_PDC_MATCH_VALUE_HI (4 * 0x00a)    /* :247 */
#define RSCC_PDC_SLAVE_ID_DRV0  (4 * 0x00b)    /* :248 RSCC_PDC_SLAVE_ID_DRV0 */
#define RSCC_HIDDEN_TCS_CMD0_ADDR (4 * 0x00d)  /* :249 RSCC_HIDDEN_TCS_CMD0_ADDR */
#define RSCC_HIDDEN_TCS_CMD0_DATA (4 * 0x00e)  /* :250 RSCC_HIDDEN_TCS_CMD0_DATA */
#define RSCC_OVERRIDE_START_ADDR (4 * 0x100)   /* :255 RSCC_OVERRIDE_START_ADDR */
#define RSCC_SEQ_BUSY_DRV0      (4 * 0x101)    /* :256 RSCC_SEQ_BUSY_DRV0 */
#define RSCC_SEQ_MEM_0_DRV0_A7  (4 * 0x154)    /* :257 RSCC_SEQ_MEM_0_DRV0_A740 (A7XX) -- "The second spin of A7xx GPUs messed with some register offsets", a6xx_gmu.c a6xx_gmu_rpmh_init */
#define RSCC_TCS0_DRV0_STATUS   (4 * 0x346)    /* :259 RSCC_TCS0_DRV0_STATUS */

/* CX on and the GMU's clock running: what steps 6 on need (steps 4 and 5 give it). */
static bool
gmu_ready(void)
{
	if (!cx_is_on() || !cbcr_runs(rd(gpucc.base + GPUCC_CX_GMU_CBCR))) {
		printf("adreno7: %u: CX or the GMU's clock is off: steps 4 and 5\n", step);
		return false;
	}
	return true;
}

/* How fast a counter of the GMU's counts, over 10 ms of the kernel's clock. */
static uint32_t
counter_hz(uint32_t offset)
{
	uint64_t start, nanos;
	uint32_t before, counted;

	start = mach_absolute_time();
	before = rd(gmu.base + offset);
	sleep_ms(10);
	counted = rd(gmu.base + offset) - before;
	absolutetime_to_nanoseconds(mach_absolute_time() - start, &nanos);
	return nanos ? (uint32_t)((uint64_t)counted * NSEC_PER_SEC / nanos) : 0;
}

static const char *
crystal(uint32_t hz)
{
	return hz > 18000000 && hz < 20500000 ? "the 19.2 MHz crystal: it counts" : hz ? "not the crystal's 19.2 MHz" : "it stands";
}

static bool
step_first_words(void)
{
	uint32_t hz;

	if (!gmu_ready()) {
		return false;
	}
	announce("read registers of the GMU: the first words from the GPU block itself");
	safe(&gmu, "CX is on since step 4 (the GMU is of the CX half), and step 5 saw gpu_cc_cx_gmu_clk running; the counters count the crystal, which gpu_cc_cxo_clk carries");
	get(&gmu, "cm3_sysreset", GMU_CM3_SYSRESET);
	get(&gmu, "cm3_boot_config", GMU_CM3_BOOT_CONFIG);
	get(&gmu, "cm3_fw_init_result", GMU_CM3_FW_INIT_RESULT);
	get(&gmu, "cm3_cfg", GMU_CM3_CFG);
	get(&gmu, "hfi_ctrl_status", GMU_HFI_CTRL_STATUS);
	get(&gmu, "hfi_version_info", GMU_HFI_VERSION_INFO);
	get(&gmu, "general_0", GMU_GENERAL_0);
	get(&gmu, "general_7", GMU_GENERAL_7);
	get(&gmu, "sptprac_pwr_clk_status", GMU_SPTPRAC_PWR_CLK_STATUS);
	get(&gmu, "ao_host_interrupt_status", GMU_AO_HOST_INTERRUPT_STATUS);
	get(&gmu, "rscc_control_ack", GMU_RSCC_CONTROL_ACK);
	get(&gmu, "ahb_fence_status", GMU_AHB_FENCE_STATUS);
	get(&gmu, "always_on_counter_h", GMU_ALWAYS_ON_COUNTER_H);
	get(&gmu, "always_on_counter_l", GMU_ALWAYS_ON_COUNTER_L);
	hz = counter_hz(GMU_ALWAYS_ON_COUNTER_L);
	printf("adreno7: %u: the always-on counter Linux reads for this GPU: %u Hz, %s\n", step, hz, crystal(hz));

	announce("read the GPU's bus interface and the GMU's channel to RPMh");
	safe(&gbif, "the bus interface is of the CX half (0x3d0f000), on since step 4, on the register bus's clock (gpu_cc_ahb_clk, step 5)");
	get(&gbif, "scache_cntl0", GBIF_SCACHE_CNTL0);
	get(&gbif, "qsb_side0", GBIF_QSB_SIDE0);
	get(&gbif, "halt", GBIF_HALT);
	get(&gbif, "halt_ack", GBIF_HALT_ACK);
	safe(&rscc, "Linux writes the RSC's registers at its driver's probe, before the GMU was ever resumed (a6xx_gmu.c a6xx_gmu_init: a6xx_gmu_rpmh_init); CX is on here besides");
	get(&rscc, "rsc_status0_drv0", RSCC_RSC_STATUS0_DRV0);
	get(&rscc, "pdc_slave_id_drv0", RSCC_PDC_SLAVE_ID_DRV0);
	get(&rscc, "seq_busy_drv0", RSCC_SEQ_BUSY_DRV0);
	get(&rscc, "seq_mem_0_drv0", RSCC_SEQ_MEM_0_DRV0_A7);
	get(&rscc, "tcs0_drv0_status", RSCC_TCS0_DRV0_STATUS);
	return true;
}

/* ---- step 7: what TrustZone does for the GPU before the GMU starts --------------------------------- */

/*
 * a6xx_gmu.c: a6xx_gmu_secure_init, the first thing Linux does once the GMU has power and clocks. For this
 * GPU it asks TrustZone, once:
 * 	if (adreno_gpu->chip_id == 0x43030b00) {
 * 		...
 * 		ret = qcom_scm_gpu_init_regs(QCOM_SCM_GPU_ALWAYS_EN_REQ |
 * 					     QCOM_SCM_GPU_BCL_EN_REQ);
 * (a6xx_gmu.c:1224-1229). The A750's branch below it asks for the temperature sensors instead (TSENSE_EN_REQ)
 * and then reads CX_MISC_SW_FUSE_VALUE: this GPU's branch reads nothing. The call is one SMC with one plain
 * number (qcom_scm.c qcom_scm_gpu_init_regs: ".svc = QCOM_SCM_SVC_GPU, .cmd = QCOM_SCM_SVC_GPU_INIT_REGS,
 * .arginfo = QCOM_SCM_ARGS(1), .args[0] = gpu_req"), which the hypervisor passes on. The SMC itself is
 * board/scm.h's, as board/adreno.c and the tablet's DSP drivers make theirs.
 */
#define SCM_GPU_INIT_REGS       SCM_CALL(0x28, 1)       /* drivers/firmware/qcom/qcom_scm.h: "#define QCOM_SCM_SVC_GPU 0x28", "#define QCOM_SCM_SVC_GPU_INIT_REGS 0x01" */
#define SCM_GPU_ALWAYS_EN_REQ   (1u << 0)       /* include/linux/firmware/qcom/qcom_scm.h: "#define QCOM_SCM_GPU_ALWAYS_EN_REQ BIT(0)": "Request TZ to program set of access controlled registers necessary irrespective of any features" */
#define SCM_GPU_BCL_EN_REQ      (1u << 1)       /* ...: "#define QCOM_SCM_GPU_BCL_EN_REQ BIT(1)": "Request TZ to program BCL id to access controlled register when BCL is enabled" */

/* dt: qcom,kgsl-3d0 "cx_mem" at 0x3d9e000, 0x1000 long; words: a6xx.xml, its A6XX_CX_MISC domain */
static struct block cx_misc = { "cx_misc", 0x03d9e000, 0x1000 };
#define CX_MISC_TCM_RET_CNTL    (4 * 0x039)     /* a6xx.xml:5133 CX_MISC_TCM_RET_CNTL (A7XX-): 1, the GMU's memories kept through a collapse -- a6xx_gmu_resume: "TCM_RET_CNTL) == 1 ? GMU_WARM_BOOT : GMU_COLD_BOOT" */
/* CX_MISC_SW_FUSE_VALUE is word 0x400 of this block (a6xx.xml:5139): past the 0x1000 the tablet's tree gives "cx_mem" (SM8550 gives its A740 the same 0x1000, SM8650 its A750 0x2000), and Linux reads it only for an A750 or an a8xx (a6xx_gmu_secure_init): it is not read here. */

/* One call. What TrustZone returns: 0 or an error of its own, and a word of answer. */
static int32_t
scm_call(const char *what, uint64_t function, uint64_t arguments, uint64_t first, uint64_t second, uint64_t third,
    uint64_t *answer)
{
	int result;

	printf("adreno7: %u: about to ask TrustZone %s: smc %#llx (%#llx, %#llx, %#llx)\n", step, what, function, first, second,
	    third);
	hold();
	result = hakios_scm_call(function, arguments, first, second, third, answer);
	if (result == SCM_GAVE_UP) {
		printf("adreno7: %u: TrustZone keeps saying the call was interrupted\n", step);
		return -1;
	}
	printf("adreno7: %u: TrustZone returns %d, answer %#llx\n", step, result, *answer);
	return result;
}

/* A call with one plain number. */
static int32_t
scm(const char *what, uint64_t function, uint64_t first, uint64_t *answer)
{
	return scm_call(what, function, SCM_ONE_VALUE, first, 0, 0, answer);
}

static bool
step_trustzone(void)
{
	uint64_t answer = 0;
	uint32_t hz;
	int32_t result;

	if (!gmu_ready()) {
		return false;
	}
	announce("read the GMU's always-on counters, and whether its memories were kept");
	safe(&gmu, "as in step 6: CX on, the GMU's clocks seen running in step 5");
	get(&gmu, "always_on_counter_l", GMU_ALWAYS_ON_COUNTER_L);
	hz = counter_hz(GMU_ALWAYS_ON_COUNTER_L);
	printf("adreno7: %u: the always-on counter Linux reads for this GPU: %u Hz, %s\n", step, hz, crystal(hz));
	get(&gmu, "cx_ao_counter_h", GMU_CX_AO_COUNTER_H);
	get(&gmu, "cx_ao_counter_l", GMU_CX_AO_COUNTER_L);
	hz = counter_hz(GMU_CX_AO_COUNTER_L);
	printf("adreno7: %u: the a750 family's own counter (read for the record; Linux reads it for those only): %u Hz, %s\n",
	    step, hz, crystal(hz));
	safe(&cx_misc, "it is the CX half's (\"cx_mem\" in the tree), on since step 4");
	get(&cx_misc, "tcm_ret_cntl", CX_MISC_TCM_RET_CNTL);
	printf("adreno7: %u: the fuse word (CX_MISC_SW_FUSE_VALUE, word 0x400) is not read: it lies past the %#x the tablet's "
	    "tree gives this block, and Linux reads it for an A750 or an a8xx only\n", step, cx_misc.size);

	announce("TRUSTZONE: ask what Linux asks first: is the call \"is this call available\" available");
	if (scm("whether it can be asked", SCM_FAST | SCM_64 | SCM_SIP | SCM_IS_CALL_AVAILABLE, SCM_SIP | SCM_IS_CALL_AVAILABLE,
	    &answer) != 0 || answer != 1) {
		printf("adreno7: %u: TrustZone does not answer the way it answers Linux: not asking it more\n", step);
		return false;
	}
	answer = 0;
	result = scm("whether it has the GPU's call (service 0x28, command 1)", SCM_64 | SCM_SIP | SCM_IS_CALL_AVAILABLE,
	    SCM_SIP | SCM_GPU_INIT_REGS, &answer);
	printf("adreno7: %u: %s\n", step, result == 0 && answer == 1 ? "it has" : "it says it has not: asking all the same, "
	    "as Linux does without asking first (a call it does not have only comes back with an error)");

	announce("TRUSTZONE: ask it to program the GPU's access controlled registers and its BCL, as Linux does for this GPU "
	    "before the GMU's firmware starts (QCOM_SCM_GPU_ALWAYS_EN_REQ | QCOM_SCM_GPU_BCL_EN_REQ: 0x3)");
	answer = 0;
	result = scm("to program the GPU's registers", SCM_64 | SCM_SIP | SCM_GPU_INIT_REGS,
	    SCM_GPU_ALWAYS_EN_REQ | SCM_GPU_BCL_EN_REQ, &answer);

	announce("read again the counters, as Linux reads them after its call (a6xx_gmu_get_timestamp)");
	get(&gmu, "always_on_counter_l", GMU_ALWAYS_ON_COUNTER_L);
	hz = counter_hz(GMU_ALWAYS_ON_COUNTER_L);
	printf("adreno7: %u: the always-on counter Linux reads for this GPU now: %u Hz, %s\n", step, hz, crystal(hz));
	get(&gmu, "cx_ao_counter_l", GMU_CX_AO_COUNTER_L);
	hz = counter_hz(GMU_CX_AO_COUNTER_L);
	printf("adreno7: %u: the a750 family's own counter now: %u Hz, %s\n", step, hz, crystal(hz));
	if (result != 0) {
		printf("adreno7: %u: TrustZone did not do it (%d): without it Linux does not start the GMU\n", step, result);
		return false;
	}
	printf("adreno7: %u: TrustZone did what Linux asks of it here\n", step);
	return true;
}

/* ---- steps 8 and 9: the SMMU in front of the GPU ------------------------------------------------------- */

/*
 * dt: kgsl-smmu@3da0000 (qcom,adreno-smmu, qcom,smmu-500: an Arm MMU-500), 0x40000 long, with 25 context
 * interrupts besides its global one. Its streams (the dt's "iommus"): 0 the GPU (gfx3d_user), 2 the secure
 * world's (gfx3d_secure), 5 the GMU, each with the mask 0. Its clocks are step 5's -- "hlos" is
 * gpu_cc_hlos1_vote_gpu_smmu_clk and "ahb" gpu_cc_ahb_clk -- and the global controller's ("bus" is
 * gcc_gpu_memnoc_gfx, "iface" gcc_gpu_snoc_dvm_gfx), which step 5 turned on too. The registers' words:
 * board/smmu.h (Linux drivers/iommu/arm/arm-smmu/arm-smmu.h).
 */
static struct block smmu = { "smmu", 0x03da0000, 0x40000 };
#define SMMU_IDR2               0x028           /* arm-smmu.h: ARM_SMMU_IDR2: [9:8] the input address size, [7:4] the output's */
#define SMMU_IDR7               0x03c           /* ARM_SMMU_IDR7 */
#define SMMU_SMR_VALID          (1u << 31)      /* arm-smmu.h: ARM_SMMU_SMR_VALID BIT(31) */

static uint32_t smmu_page, smmu_pages, smmu_contexts, smmu_matches;

static bool
smmu_ready(void)
{
	if (!gmu_ready()) {
		return false;
	}
	if (!cbcr_runs(rd(gpucc.base + GPUCC_HLOS1_VOTE_GPU_SMMU_CBCR))) {
		printf("adreno7: %u: the SMMU's clock is off: step 5\n", step);
		return false;
	}
	return true;
}

/* The layout of the SMMU's register space from its ID registers; false if it is not what the device tree says. */
static bool
smmu_layout(void)
{
	uint32_t idr0 = get(&smmu, "idr0", SMMU_IDR0), idr1 = get(&smmu, "idr1", SMMU_IDR1);

	smmu_page = idr1 >> 31 ? 0x10000 : 0x1000;
	smmu_pages = 2u << (idr1 >> 28 & 7);
	smmu_contexts = idr1 & 0xff;
	smmu_matches = idr0 & 0xff;
	printf("adreno7: %u: SMMU: %u stream match registers, %u contexts, %u pages of %#x before the contexts' own\n", step,
	    smmu_matches, smmu_contexts, smmu_pages, smmu_page);
	if (2 * smmu_pages * smmu_page != smmu.size) {
		printf("adreno7: %u: that makes %#x of registers, the device tree says %#x: not reading further\n", step,
		    2 * smmu_pages * smmu_page, smmu.size);
		return false;
	}
	return true;
}

static bool
step_smmu(void)
{
	uint32_t smr, unused = 0;

	if (!smmu_ready()) {
		return false;
	}
	announce("read the ID registers of the GPU's SMMU: global registers, which the hypervisor may answer for (as on the reference phone)");
	safe(&smmu, "the SMMU is of the CX half (on since step 4), and its clock gpu_cc_hlos1_vote_gpu_smmu_clk was seen running in step 5: Linux programs the SMMU after the same clocks are on");
	if (!smmu_layout()) {
		return false;
	}
	get(&smmu, "idr2", SMMU_IDR2);
	get(&smmu, "idr7", SMMU_IDR7);
	get(&smmu, "scr0", SMMU_SCR0);
	get(&smmu, "sgfsr", SMMU_SGFSR);

	announce("read the SMMU's stream table and the kinds of its contexts, as the boot loader and hypervisor left them");
	get(&smmu, "smr 0", SMMU_SMR(0));
	get(&smmu, "s2cr 0", SMMU_S2CR(0));
	for (uint32_t i = 0; i < smmu_matches && i < 128; i++) {
		smr = peek(&smmu, SMMU_SMR(i));
		if (smr & SMMU_SMR_VALID) {
			printf("adreno7: %u: stream match %u: smr %#x (stream %#x, mask %#x), s2cr %#x\n", step, i, smr, smr & 0xffff,
			    smr >> 16 & 0x7fff, peek(&smmu, SMMU_S2CR(i)));
		} else {
			unused++;
		}
	}
	printf("adreno7: %u: %u stream match registers unused\n", step, unused);
	get(&smmu, "cbar 0", smmu_page + SMMU_CBAR(0));
	for (uint32_t i = 0; i < smmu_contexts && i < 32; i += 4) {
		printf("adreno7: %u: cbar %u-%u: %#x %#x %#x %#x\n", step, i, i + 3, peek(&smmu, smmu_page + SMMU_CBAR(i)),
		    i + 1 < smmu_contexts ? peek(&smmu, smmu_page + SMMU_CBAR(i + 1)) : 0,
		    i + 2 < smmu_contexts ? peek(&smmu, smmu_page + SMMU_CBAR(i + 2)) : 0,
		    i + 3 < smmu_contexts ? peek(&smmu, smmu_page + SMMU_CBAR(i + 3)) : 0);
	}
	return true;
}

/*
 * Only context 0, the one Linux gives the GPU itself: of the others at least one belongs to
 * TrustZone (secure content), and not all can be expected to answer.
 */
static bool
step_smmu_context(void)
{
	uint32_t context;

	if (!smmu_ready()) {
		return false;
	}
	announce("read translation context 0 of the SMMU: registers of the hardware itself, not the hypervisor's");
	safe(&smmu, "the context banks are of the CX half as well (on since step 4, its clocks since step 5)");
	if (!smmu_layout()) {
		return false;
	}
	context = smmu_pages * smmu_page;
	get(&smmu, "cb0 sctlr", context + SMMU_CB_SCTLR);
	get(&smmu, "cb0 ttbr0, low", context + SMMU_CB_TTBR0);
	get(&smmu, "cb0 ttbr0, high", context + SMMU_CB_TTBR0 + 4);
	get(&smmu, "cb0 ttbr1, high", context + SMMU_CB_TTBR1 + 4);
	get(&smmu, "cb0 tcr", context + SMMU_CB_TCR);
	get(&smmu, "cb0 fsr", context + SMMU_CB_FSR);
	return true;
}

/* ---- step 10: the GMU's memory -------------------------------------------------------------------------- */

/*
 * The GMU's firmware is loaded by writing it through these registers into its processor's memory
 * while the processor is held in reset (a6xx_gmu_fw_load; on the A7xx too, at the same words: the
 * data memory at GMU_CM3_DTCM_START, 0x1c400). Two words go there and back, and what was there is
 * put back.
 */
#define GMU_DTCM                GMU_WORD(0x1c400)       /* a6xx_gmu.xml:46 GMU_CM3_DTCM_START (0x3d71000): a6xx_gmu.c a6xx_gmu_fw_load writes the data memory's blocks through it */
#define GMU_ITCM                GMU_WORD(0x1b400)       /* :45 GMU_CM3_ITCM_START (0x3d6d000) */
#define GMU_CORE_FW_VERSION     GMU_WORD(0x1d3f8)       /* :55 GMU_CORE_FW_VERSION: the last words of the data memory, the loaded firmware's versions */
#define GMU_FW_RUNNING          0xbabeface      /* a6xx_gmu.c a6xx_gmu_start: reset_val "if (val <= 0x20010004)", mask 0xffffffff; newer firmware: mask 0x1ff, reset_val 0x100 */
#define GMU_OLD_FIRMWARE        0x20010004
#define GMU_STARTED_MASK        0x1ff
#define GMU_STARTED             0x100

static bool
step_gmu_memory(void)
{
	static const uint32_t pattern[2] = { 0x600d0001, 0x0a110002 };
	uint32_t was[2], back[2];

	if (!gmu_ready()) {
		return false;
	}
	announce("GMU memory: hold the GMU's processor in reset, write two words into its data memory (0x3d71000), read them back, and put back what was there");
	safe(&gmu, "as in step 6: CX on, the GMU's clocks seen running in step 5");
	if (get(&gmu, "cm3_fw_init_result", GMU_CM3_FW_INIT_RESULT) == GMU_FW_RUNNING) {
		printf("adreno7: %u: firmware is running in the GMU: leaving its memory alone\n", step);
		return false;
	}
	if (get(&gmu, "cm3_sysreset", GMU_CM3_SYSRESET) != 1) {
		put(&gmu, "cm3_sysreset", GMU_CM3_SYSRESET, 1);
		get(&gmu, "cm3_sysreset", GMU_CM3_SYSRESET);
	}
	for (int i = 0; i < 2; i++) {
		was[i] = get(&gmu, "dtcm", GMU_DTCM + 4 * i);
	}
	for (int i = 0; i < 2; i++) {
		put(&gmu, "dtcm", GMU_DTCM + 4 * i, pattern[i]);
	}
	for (int i = 0; i < 2; i++) {
		back[i] = get(&gmu, "dtcm", GMU_DTCM + 4 * i);
	}
	for (int i = 0; i < 2; i++) {
		put(&gmu, "dtcm", GMU_DTCM + 4 * i, was[i]);
	}
	printf("adreno7: %u: the GMU's memory %s\n", step, back[0] == pattern[0] && back[1] == pattern[1] ?
	    "TAKES WHAT IS WRITTEN: its firmware can be loaded" : "does not hold what was written");
	return back[0] == pattern[0] && back[1] == pattern[1];
}

/* ---- helpers for what follows ----------------------------------------------------------------------------- */

/* Until every write to memory so far has been carried out (board/cache.h). */
static void
settle(void)
{
	hakios_barrier();
}

/* Push what this processor has written to a stretch of memory out of its cache, and forget it: the GPU block reads memory. */
static void
to_memory(vm_offset_t start, vm_size_t size)
{
	hakios_cache_flush(start, start + size);
	hakios_barrier();
}

static bool
wait_for(struct block *b, uint32_t offset, uint32_t mask, uint32_t value, uint32_t ms)
{
	need(b);
	for (uint32_t i = 0;; i++) {
		uint32_t got;

		hakios_mmio_watch("a register waited for", b->phys + offset);
		got = rd(b->base + offset);
		hakios_mmio_watch(NULL, 0);
		if ((got & mask) == value) {
			return true;
		}
		if (i >= ms * 10) {
			return false;
		}
		sleep_us(100);
	}
}

/*
 * A file of the small image that travels with the kernel (userland/build.sh puts the GPU's firmware
 * into its directory fw/), found in the memory of the RAM disk itself: board/image.c, as board/adreno.c
 * reads its own.
 */
extern const uint8_t *hakios_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);

static const uint8_t *
image_file(const char *directory, const char *name, uint64_t *size)
{
	int disk = -1;
	const uint8_t *data = hakios_image_file(directory, name, size, &disk);       /* (board/image.c) */

	if (data != NULL) {
		printf("adreno7: %u: %s/%s: %llu bytes in the image of /dev/md%d\n", step, directory, name, *size, disk);
		return data;
	}
	printf("adreno7: %u: no %s/%s in the small image: the tablet's /vendor/firmware/%s goes into fw-gpu/ and "
	    "userland/build.sh puts it into fw/\n", step, directory, name, name);
	return NULL;
}

/* ---- memory the GPU block reaches ------------------------------------------------------------------- */

/*
 * Whatever in the GPU block reads or writes memory -- the GMU's processor, later the 3D core --
 * does it through the SMMU, which makes of the address it uses ("the GPU's address" below) a
 * physical one by walking page tables of ours, as a processor's MMU does: three levels of 4K
 * pages, 39 bits of address (dt: qcom,use-3-lvl-tables), 36 of output (step 8: idr2 0x5511). How
 * many such translations ("contexts") the SMMU has, its IDR1 says (step 8; the device tree gives it 25
 * context interrupts), and a table says which stream of requests -- 0 the 3D core, 5 the GMU (dt: iommus,
 * with the mask 0 here); 2 is the secure world's, not ours -- goes through which. Formats and the order
 * of programming: Linux drivers/iommu/arm/arm-smmu*.c and io-pgtable-arm.c; as board/adreno.c.
 */
#define PTE_TABLE               3ull
#define PTE_PAGE                3ull
#define PTE_CACHED              (1ull << 2)     /* memory attribute 1 of SMMU_MAIR0; without it 0, uncached */
#define PTE_UNPRIVILEGED        (1ull << 6)     /* the 3D core's accesses are; the GMU's are not */
#define PTE_SHARED              (2ull << 8)
#define PTE_INNER               (3ull << 8)     /* inner shareable: what Linux's IOMMU_CACHE has the GPU's cached pages (io-pgtable-arm.c: ARM_LPAE_PTE_SH_IS) */
#define PTE_ACCESSED            (1ull << 10)
#define PTE_NOT_GLOBAL          (1ull << 11)
#define PTE_ADDRESS             0x0000fffffffff000ull
#define PTE_GMU                 (PTE_SHARED | PTE_ACCESSED | PTE_NOT_GLOBAL)

/* the SMMU's registers and the words this tree's drivers write into a context: board/smmu.h (as board/adreno.c) */
#define SMMU_S2CR_FAULT         (2u << 16)      /* arm-smmu.h: ARM_SMMU_S2CR_TYPE_FAULT, a stream that goes nowhere */
#define SMMU_STREAM_MASK        0x0             /* dt: the second cell of every "iommus" of this SMMU */
#define SMMU_SCTLR_ON           (1u << 0 | 1u << 1 | 1u << 2 | 1u << 5 | 1u << 12) /* a context on; its faults recorded and no interrupt taken (as board/adreno.c writes it) */

#define SPACE_TABLES            2048

struct gpu_space {
	const char *name;
	uint32_t context;               /* which of the SMMU's */
	uint32_t control;               /* bits of its control register besides the usual */
	uint32_t table_count;
	uint64_t *root;
	struct {
		uint64_t phys;
		uint64_t *table;
	} tables[SPACE_TABLES];
};

static uint64_t *
space_new_table(struct gpu_space *space)
{
	static vm_offset_t spare;
	static unsigned spare_left;
	uint64_t *table;

	if (space->table_count == SPACE_TABLES) {
		return NULL;
	}
	if (spare_left == 0) {
		if (kmem_alloc(kernel_map, &spare, PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
		    KERN_SUCCESS) {
			return NULL;
		}
		spare_left = PAGE_SIZE / 4096;
	}
	table = (uint64_t *)(spare + PAGE_SIZE - 4096 * spare_left--);
	space->tables[space->table_count].phys = kvtophys((vm_offset_t)table);
	space->tables[space->table_count++].table = table;
	return table;
}

/* The table an entry of a higher table leads to; made if the entry is empty. */
static uint64_t *
space_next(struct gpu_space *space, uint64_t *entry)
{
	uint64_t *table;

	if (*entry & 1) {
		for (uint32_t i = 0; i < space->table_count; i++) {
			if (space->tables[i].phys == (*entry & PTE_ADDRESS)) {
				return space->tables[i].table;
			}
		}
		return NULL;
	}
	table = space_new_table(space);
	if (table != NULL) {
		*entry = kvtophys((vm_offset_t)table) | PTE_TABLE;
	}
	return table;
}

/* One 4K page. */
static bool
space_map(struct gpu_space *space, uint64_t address, uint64_t phys, uint64_t attributes)
{
	uint64_t *level2, *level3;

	if (address >> 39 || phys >> 36 || (space->root == NULL && (space->root = space_new_table(space)) == NULL)) {
		return false;
	}
	level2 = space_next(space, &space->root[address >> 30 & 0x1ff]);
	level3 = level2 == NULL ? NULL : space_next(space, &level2[address >> 21 & 0x1ff]);
	if (level3 == NULL) {
		return false;
	}
	level3[address >> 12 & 0x1ff] = phys | attributes | PTE_PAGE;
	return true;
}

/* The SMMU reads the tables from memory, not from this processor's cache. */
static void
space_commit(struct gpu_space *space)
{
	for (uint32_t i = 0; i < space->table_count; i++) {
		to_memory((vm_offset_t)space->tables[i].table, 4096);
	}
}

/* Memory of ours that the GPU block sees at an address of its own. */
struct gpu_block {
	uint64_t address;               /* the GPU's */
	uint32_t size;
	vm_offset_t memory;             /* ours */
};

static bool
block_new(struct gpu_space *space, struct gpu_block *block, uint64_t address, uint32_t size, uint64_t attributes)
{
	block->address = address;
	block->size = (size + 4095) & ~4095u;
	if (kmem_alloc(kernel_map, &block->memory, round_page(block->size), KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		printf("adreno7: %u: no %#x bytes of memory\n", step, block->size);
		return false;
	}
	for (uint32_t offset = 0; offset < block->size; offset += 4096) {
		if (!space_map(space, address + offset, kvtophys(block->memory + offset), attributes)) {
			printf("adreno7: %u: cannot map %#llx for %s\n", step, address + offset, space->name);
			return false;
		}
	}
	to_memory(block->memory, block->size);
	printf("adreno7: %u: %s sees %#llx..%#llx in memory of ours (from %#llx)\n", step, space->name, address,
	    address + block->size - 1, kvtophys(block->memory));
	return true;
}

/* A second view of a block without this processor's cache in between, for memory both sides write. Blocks in one piece only. */
static vm_offset_t
block_uncached(const struct gpu_block *block)
{
	uint64_t phys = kvtophys(block->memory);

	for (uint32_t offset = 0; offset < block->size; offset += 4096) {
		if (kvtophys(block->memory + offset) != phys + offset) {
			return 0;
		}
	}
	return ml_io_map_wcomb(phys, block->size);
}

static uint32_t
smmu_context(const struct gpu_space *space)
{
	return (smmu_pages + space->context) * smmu_page;
}

/* What a context has recorded of a request it could not serve. */
static bool
space_faulted(const struct gpu_space *space)
{
	uint32_t context = smmu_context(space), status = rd(smmu.base + context + SMMU_CB_FSR);

	if ((status & SMMU_FSR_ALL) == 0) {
		return false;
	}
	printf("adreno7: %u: THE SMMU REFUSED %s: status %#x, address %#llx, syndrome %#x\n", step, space->name, status,
	    (uint64_t)rd(smmu.base + context + SMMU_CB_FAR + 4) << 32 | rd(smmu.base + context + SMMU_CB_FAR),
	    rd(smmu.base + context + SMMU_CB_FSYNR0));
	return true;
}

/* Give a context our tables and send a stream through it; `match` is the entry of the stream table to use. */
static bool
space_on(struct gpu_space *space, uint32_t match, uint32_t stream)
{
	uint32_t context = smmu_context(space);
	uint64_t root = space->tables[0].phys | (uint64_t)space->context << 48;        /* tagged with the context's number */

	space_commit(space);
	put(&smmu, "cb sctlr", context + SMMU_CB_SCTLR, 0);
	put(&smmu, "cba2r", smmu_page + SMMU_CBA2R(space->context), SMMU_CBA2R_64_BIT);
	put(&smmu, "cbar", smmu_page + SMMU_CBAR(space->context), SMMU_CBAR_STAGE_1);
	put(&smmu, "cb tcr2", context + SMMU_CB_TCR2, SMMU_TCR2);
	put(&smmu, "cb tcr", context + SMMU_CB_TCR, SMMU_TCR_39_BITS);
	put(&smmu, "cb ttbr0, low", context + SMMU_CB_TTBR0, (uint32_t)root);
	put(&smmu, "cb ttbr0, high", context + SMMU_CB_TTBR0 + 4, (uint32_t)(root >> 32));
	put(&smmu, "cb ttbr1, low", context + SMMU_CB_TTBR1, 0);
	put(&smmu, "cb ttbr1, high", context + SMMU_CB_TTBR1 + 4, 0);
	put(&smmu, "cb mair0", context + SMMU_CB_MAIR0, SMMU_MAIR0);
	put(&smmu, "cb mair1", context + SMMU_CB_MAIR1, 0);
	put(&smmu, "cb fsr", context + SMMU_CB_FSR, SMMU_FSR_ALL);
	put(&smmu, "cb tlbiasid", context + SMMU_CB_TLBIASID, space->context);
	put(&smmu, "cb tlbsync", context + SMMU_CB_TLBSYNC, 1);
	if (!wait_for(&smmu, context + SMMU_CB_TLBSTATUS, 1, 0, 100)) {
		printf("adreno7: %u: the SMMU does not finish forgetting old translations (%#x)\n", step,
		    rd(smmu.base + context + SMMU_CB_TLBSTATUS));
		return false;
	}
	put(&smmu, "cb sctlr", context + SMMU_CB_SCTLR, SMMU_SCTLR_ON | space->control);
	put(&smmu, "s2cr", SMMU_S2CR(match), space->context);
	put(&smmu, "smr", SMMU_SMR(match), SMMU_SMR_VALID | SMMU_STREAM_MASK << 16 | stream);
	if (get(&smmu, "smr", SMMU_SMR(match)) != (SMMU_SMR_VALID | SMMU_STREAM_MASK << 16 | stream) ||
	    (get(&smmu, "s2cr", SMMU_S2CR(match)) & 0x300ff) != space->context ||
	    (get(&smmu, "cbar", smmu_page + SMMU_CBAR(space->context)) & 0x30000) != (SMMU_CBAR_STAGE_1 & 0x30000) ||
	    !(get(&smmu, "cb sctlr", context + SMMU_CB_SCTLR) & 1) ||
	    get(&smmu, "cb ttbr0, low", context + SMMU_CB_TTBR0) != (uint32_t)root ||
	    get(&smmu, "cb ttbr0, high", context + SMMU_CB_TTBR0 + 4) != (uint32_t)(root >> 32)) {
		printf("adreno7: %u: the SMMU did not take what was written: stream %u is not going through context %u\n", step,
		    stream, space->context);
		return false;
	}
	get(&smmu, "cb tcr", context + SMMU_CB_TCR);
	get(&smmu, "cb fsr", context + SMMU_CB_FSR);
	get(&smmu, "sgfsr", SMMU_SGFSR);
	printf("adreno7: %u: stream %u goes through context %u: %s reaches our memory\n", step, stream, space->context, space->name);
	return true;
}

/* A stream goes nowhere again, and its context translates nothing. */
static void
space_off(struct gpu_space *space, uint32_t match)
{
	wr(smmu.base + SMMU_SMR(match), 0);
	wr(smmu.base + SMMU_S2CR(match), SMMU_S2CR_FAULT);
	wr(smmu.base + smmu_context(space) + SMMU_CB_SCTLR, 0);
}

/* ---- step 11: memory for the GMU ------------------------------------------------------------------------ */

/*
 * The GMU is a Cortex-M3 with 16K of code memory and 16K of data memory of its own (step 10); the
 * rest of its firmware and everything it shares with us it reaches through the SMMU, at addresses
 * the firmware file names: a file of blocks, each "this goes at address A" or, with no data, "I
 * need N bytes at address A" (a6xx_gmu.c: a6xx_gmu_fw_load, and the vendor's gen7_gmu_parse_fw). This
 * GPU's file, gen71100_gmu.bin (80680 bytes), has 15 blocks: nine "needs", two of them of the kind that is
 * kept (at 0x60000000 and 0x60001000: Linux's "dummy" page is guessed to be those, a6xx_gmu.c
 * a6xx_gmu_memory_probe: "there is no indication that these correspond to "dummy" or "debug" regions"), and
 * four with data, one of them at 0x4000 -- past the 16K of the code memory, so into memory of ours, as
 * Linux's icache region at 0x04000 takes it. The log and the message page have no address of their own:
 * a6xx_gmu_memory_alloc, "no fixed address - use GMU's uncached range": 0x60000000 on.
 */
#define GMU_ITCM_ADDRESS        0x00000000u     /* a6xx_gmu.c a6xx_gmu_fw_load: "u32 itcm_base = 0x00000000" */
#define GMU_DTCM_ADDRESS        0x10004000u     /* ... "if (adreno_is_a650_family(adreno_gpu) || adreno_is_a7xx(adreno_gpu) || adreno_is_a8xx(adreno_gpu)) dtcm_base = 0x10004000" */
#define GMU_TCM_SIZE            0x4000u         /* ... in_range(blk->addr, itcm_base, SZ_16K) */
#define GMU_UNCACHED            0x60000000u     /* a6xx_gmu_memory_alloc: "range_start = 0x60000000 + PAGE_SIZE" */
#define GMU_UNCACHED_END        0x80000000u     /* ... "range_end = 0x80000000" */
#define GMU_LOG_SIZE            0x4000u
#define GMU_HFI_SIZE            0x4000u
#define GMU_STREAM              5               /* dt: qcom,gmu "iommus" = <0x1c2 0x05 0x00> */
#define GMU_MATCH               1               /* entry of the stream table; 0 is kept for the 3D core */
#define GMU_REGIONS             16
#define GMU_REGION_MOST         0x1000000u      /* a6xx_gmu_memory_probe: "a6xx_gmu_memory_alloc(gmu, &gmu->icache, SZ_16M - SZ_16K, 0x04000, "icache")" */

struct gmu_firmware_block {
	uint32_t address, size, type, value;
};
#define GMU_BLOCK_NEEDS         1               /* types of blocks without data: memory wanted, value = bytes */
#define GMU_BLOCK_NEEDS_KEPT    7               /* (2 to 6: the versions of its parts, in value) */

static struct gpu_space gmu_space = { .name = "the GMU", .context = 1 };
static struct gpu_block gmu_regions[GMU_REGIONS], gmu_log, gmu_hfi;
static unsigned gmu_region_count;
static const uint8_t *gmu_firmware;
static uint64_t gmu_firmware_size;
static bool gmu_space_is_on, gmu_runs, rscc_set_up, tcm_retained, hfi_up, gmu_started, core_asked;
static bool core_is_on, core_space_is_on, core_runs, zap_is_loaded;    /* steps 18 to 21 */

static bool
in_tcm(uint32_t address, uint32_t size)
{
	return (address - GMU_ITCM_ADDRESS < GMU_TCM_SIZE && address - GMU_ITCM_ADDRESS + size <= GMU_TCM_SIZE) ||
	       (address - GMU_DTCM_ADDRESS < GMU_TCM_SIZE && address - GMU_DTCM_ADDRESS + size <= GMU_TCM_SIZE);
}

/* Which region holds address..address+size; -1 none, -2 one holds part of it. */
static int
gmu_region(uint64_t address, uint64_t size)
{
	for (unsigned i = 0; i < gmu_region_count; i++) {
		const struct gpu_block *r = &gmu_regions[i];

		if (address >= r->address && address + size <= r->address + r->size) {
			return (int)i;
		}
		if (address < r->address + r->size && address + size > r->address) {
			return -2;
		}
	}
	return -1;
}

static bool
gmu_region_new(uint32_t address, uint32_t size, const char *why)
{
	uint32_t start = address & ~4095u, end = (address + size + 4095) & ~4095u;

	if (gmu_region(start, end - start) == -2 || gmu_region_count == GMU_REGIONS || end - start > GMU_REGION_MOST) {
		printf("adreno7: %u: cannot make %#x..%#x (%s): it overlaps another, is too big, or there are too many\n", step,
		    start, end - 1, why);
		return false;
	}
	printf("adreno7: %u: %#x..%#x: %s\n", step, start, end - 1, why);
	return block_new(&gmu_space, &gmu_regions[gmu_region_count++], start, end - start, PTE_GMU);
}

/* The first address of the uncached range with `size` free after it. */
static uint32_t
gmu_free(uint32_t size)
{
	for (uint32_t at = GMU_UNCACHED; at + size <= GMU_UNCACHED_END; at += 0x4000) {
		if (gmu_region(at, size) == -1 && (gmu_log.size == 0 || at + size <= gmu_log.address ||
		    at >= gmu_log.address + gmu_log.size)) {
			return at;
		}
	}
	return 0;
}

/* Every block of the firmware once, in order; false if the file is not made of whole blocks. */
static bool
gmu_firmware_next(uint64_t *at, struct gmu_firmware_block *block, const uint8_t **data)
{
	if (*at + sizeof(*block) > gmu_firmware_size) {
		return false;
	}
	memcpy(block, gmu_firmware + *at, sizeof(*block));
	*data = gmu_firmware + *at + sizeof(*block);
	*at += sizeof(*block) + block->size;
	return *at <= gmu_firmware_size;
}

static bool
step_gmu_space(void)
{
	static const char *const kinds[8] = { "data", "needs", "core version", "core dev version", "power version",
		                              "power dev version", "HFI version", "needs, kept" };
	struct gmu_firmware_block block;
	const uint8_t *data;
	uint64_t at = 0;
	unsigned count = 0;
	uint32_t log, hfi_at;

	if (!smmu_ready()) {
		return false;
	}
	announce("find the GMU's firmware, fw/gen71100_gmu.bin, in the small image, and list its blocks");
	gmu_firmware = image_file("fw", "gen71100_gmu.bin", &gmu_firmware_size);       /* a7xx_catalog.c: "[ADRENO_FW_GMU] = "gen71100_gmu.bin"" */
	if (gmu_firmware == NULL) {
		return false;
	}
	while (gmu_firmware_next(&at, &block, &data)) {
		printf("adreno7: %u: block %u: at %#x, %#x bytes, %s (%#x), value %#x%s\n", step, count++, block.address, block.size,
		    block.size != 0 ? "data" : block.type < 8 ? kinds[block.type] : "?", block.type, block.value, block.size == 0 ? "" :
		    in_tcm(block.address, block.size) ? ": into the GMU's own memory" : ": into memory of ours");
	}
	if (at != gmu_firmware_size) {
		printf("adreno7: %u: the file does not end with a whole block (%llu of %llu bytes): not that kind of file\n", step,
		    at, gmu_firmware_size);
		return false;
	}

	announce("make the memory the firmware asks for, what its blocks outside the GMU's own memories need, a log and the "
	    "message page");
	for (at = 0; gmu_firmware_next(&at, &block, &data);) {
		if (block.size == 0 && (block.type == GMU_BLOCK_NEEDS || block.type == GMU_BLOCK_NEEDS_KEPT) && block.value != 0 &&
		    !in_tcm(block.address, block.value) && block.address < GMU_UNCACHED_END &&
		    gmu_region(block.address, block.value) == -1 &&
		    !gmu_region_new(block.address, block.value, "the firmware asks for it")) {
			return false;
		}
	}
	for (at = 0; gmu_firmware_next(&at, &block, &data);) {
		if (block.size != 0 && !in_tcm(block.address, block.size) && gmu_region(block.address, block.size) == -1 &&
		    !gmu_region_new(block.address, block.size, "for a block of the firmware, which asks for nothing there")) {
			return false;
		}
	}
	/* without a fixed address Linux maps memory for the unprivileged too (a6xx_gmu_memory_alloc: no MSM_BO_MAP_PRIV) */
	log = gmu_free(GMU_LOG_SIZE);
	if (log == 0 || !block_new(&gmu_space, &gmu_log, log, GMU_LOG_SIZE, PTE_GMU | PTE_UNPRIVILEGED)) {
		return false;
	}
	hfi_at = gmu_free(GMU_HFI_SIZE);
	if (hfi_at == 0 || !block_new(&gmu_space, &gmu_hfi, hfi_at, GMU_HFI_SIZE, PTE_GMU | PTE_UNPRIVILEGED)) {
		return false;
	}
	printf("adreno7: %u: %u regions for the firmware, the log at %#llx, the messages at %#llx; %u page tables\n", step,
	    gmu_region_count, gmu_log.address, gmu_hfi.address, gmu_space.table_count);

	announce("SMMU: give context 1 these tables and send the GMU's requests (stream 5) through it: the first writes to the SMMU");
	safe(&smmu, "the SMMU's registers answered in steps 8 and 9, on the CX half's power (step 4) and its clock (step 5)");
	if (!smmu_layout()) {
		return false;
	}
	gmu_space_is_on = true;         /* whatever of it has been written by the time something fails is taken back */
	return space_on(&gmu_space, GMU_MATCH, GMU_STREAM);
}

/* ---- step 12: the GMU's firmware ----------------------------------------------------------------------- */

static bool
step_gmu_firmware(void)
{
	struct gmu_firmware_block block;
	const uint8_t *data;
	uint32_t wrong = 0, words = 0, version;
	uint64_t at;

	if (!gmu_ready() || !gmu_space_is_on) {
		return false;
	}
	announce("GMU memory: keep the GMU's own memories through a collapse, as Linux does before loading (a6xx_gmu_fw_start: "
	    "\"if (adreno_is_a7xx(adreno_gpu)) a6xx_cx_misc_write(a6xx_gpu, REG_A7XX_CX_MISC_TCM_RET_CNTL, 1)\"");
	safe(&cx_misc, "it answered in step 7 (the CX half's, on since step 4)");
	tcm_retained = true;
	put(&cx_misc, "tcm_ret_cntl", CX_MISC_TCM_RET_CNTL, 1);
	get(&cx_misc, "tcm_ret_cntl", CX_MISC_TCM_RET_CNTL);

	announce("GMU memory: load the GMU's firmware: what goes into its own code and data memory through its registers (0x3d6d000, "
	    "0x3d71000), the rest into the memory of step 11");
	safe(&gmu, "as in step 6: CX on, the GMU's clocks seen running in step 5; the data memory took a word in step 10");
	if (get(&gmu, "cm3_sysreset", GMU_CM3_SYSRESET) != 1) {
		put(&gmu, "cm3_sysreset", GMU_CM3_SYSRESET, 1);
	}
	for (int pass = 0; pass < 2; pass++) {
		for (at = 0; gmu_firmware_next(&at, &block, &data);) {
			if (block.size == 0) {
				continue;
			}
			if (in_tcm(block.address, block.size)) {
				uint32_t registers = block.address < GMU_DTCM_ADDRESS ? GMU_ITCM + block.address - GMU_ITCM_ADDRESS :
				    GMU_DTCM + block.address - GMU_DTCM_ADDRESS;

				for (uint32_t offset = 0; offset + 4 <= block.size; offset += 4) {
					uint32_t word;

					memcpy(&word, data + offset, sizeof(word));
					if (pass == 0) {
						wr(gmu.base + registers + offset, word);
						words++;
					} else if (rd(gmu.base + registers + offset) != word) {
						wrong++;
					}
				}
			} else if (pass == 0) {
				int r = gmu_region(block.address, block.size);

				if (r < 0) {
					printf("adreno7: %u: no memory for the block at %#x\n", step, block.address);
					return false;
				}
				memcpy((void *)(gmu_regions[r].memory + (block.address - gmu_regions[r].address)), data, block.size);
				to_memory(gmu_regions[r].memory, gmu_regions[r].size);
			}
		}
		settle();
	}
	if (wrong) {
		printf("adreno7: %u: %u of %u words of the GMU's own memory do not read back as written\n", step, wrong, words);
		return false;
	}
	version = get(&gmu, "core_fw_version", GMU_CORE_FW_VERSION);
	printf("adreno7: %u: THE GMU'S FIRMWARE IS LOADED (%u words through its registers, read back right): version %u.%u.%u\n",
	    step, words, version >> 28, version >> 16 & 0xfff, version & 0xffff);
	return true;
}

/* ---- step 13: the GMU's channel to RPMh ---------------------------------------------------------------- */

/*
 * a6xx_gmu.c: a6xx_gmu_rpmh_init, the same for every a7xx (the a740 family among it, and no branch of its own
 * for this GPU): the GMU's RSC (RSCC, step 6) gets its handshake with the GPU's PDC and its sequencer's
 * program for sleep and wakeup; for an a7xx "pdc_in_aop = true", so the PDC's own program is AOP's and the
 * PDC is only started. Linux does this once, at its driver's init (a6xx_gmu_init), before the GMU is ever
 * resumed. Every word below is that function's, with its line. dt: qcom,gmu "gmu_pdc" at 0xb280000.
 */
static struct block pdc = { "pdc", 0x0b280000, 0x10000 };
#define PDC_GPU_ENABLE_PDC      (4 * 0x1140)    /* a6xx.xml, the A6XX_PDC domain: GPU_ENABLE_PDC 0x1140 */
#define PDC_GPU_SEQ_START_ADDR  (4 * 0x1148)    /* ... GPU_SEQ_START_ADDR 0x1148 */
#define RSCC_ASLEEP             (1u << 16)      /* a6xx_gmu.c a6xx_rpmh_stop: "u32 bitmask = BIT(16)", of RSC_STATUS0_DRV0 */
/* the RSCC words are with step 6's */

static bool
step_rpmh(void)
{
	/* a6xx_gmu.c a6xx_gmu_rpmh_init, "Load RSC sequencer uCode for sleep and wakeup", for a650 family and a7xx */
	static const uint32_t sequence[5] = { 0xeaaae5a0, 0xe1a1ebab, 0xa2e0a581, 0xecac82e2, 0x0020edad };

	if (!gmu_ready()) {
		return false;
	}
	announce("RPMh: read the GPU's PDC as AOP left it");
	safe(&pdc, "the PDC is the always-on processor's own block: Linux writes it at its driver's init, before the GMU was ever resumed (a6xx_gmu.c a6xx_gmu_rpmh_init: setup_pdc)");
	get(&pdc, "gpu_enable_pdc", PDC_GPU_ENABLE_PDC);
	get(&pdc, "gpu_seq_start_addr", PDC_GPU_SEQ_START_ADDR);

	announce("RPMh: program the GMU's RSC: its handshake with the PDC and its sequencer for sleep and wakeup (a6xx_gmu_rpmh_init, word for word)");
	safe(&rscc, "the RSC answered in step 6");
	rscc_set_up = true;
	put(&rscc, "rsc_status0_drv0", RSCC_RSC_STATUS0_DRV0, 1u << 24);       /* :716-717, "Disable SDE clock gating" */
	put(&rscc, "pdc_slave_id_drv0", RSCC_PDC_SLAVE_ID_DRV0, 1);                   /* :720 */
	put(&rscc, "hidden_tcs_cmd0_data", RSCC_HIDDEN_TCS_CMD0_DATA, 0);            /* :721 */
	put(&rscc, "hidden_tcs_cmd0_addr", RSCC_HIDDEN_TCS_CMD0_ADDR, 0);            /* :722 */
	put(&rscc, "hidden_tcs_cmd1_data", RSCC_HIDDEN_TCS_CMD0_DATA + 8, 0);        /* :723 "+ 2" words */
	put(&rscc, "hidden_tcs_cmd1_addr", RSCC_HIDDEN_TCS_CMD0_ADDR + 8, 0);        /* :724 */
	put(&rscc, "hidden_tcs_cmd2_data", RSCC_HIDDEN_TCS_CMD0_DATA + 16, 0x80000021);      /* :725-727 "(adreno_is_a740_family(adreno_gpu) || adreno_is_a722(adreno_gpu)) ? 0x80000021 : 0x80000000" */
	put(&rscc, "hidden_tcs_cmd2_addr", RSCC_HIDDEN_TCS_CMD0_ADDR + 16, 0);       /* :728 "+ 4" words */
	put(&rscc, "override_start_addr", RSCC_OVERRIDE_START_ADDR, 0);              /* :729 */
	put(&rscc, "pdc_seq_start_addr", RSCC_PDC_SEQ_START_ADDR, 0x4520);           /* :730 */
	put(&rscc, "pdc_match_value_lo", RSCC_PDC_MATCH_VALUE_LO, 0x4510);           /* :731 */
	put(&rscc, "pdc_match_value_hi", RSCC_PDC_MATCH_VALUE_HI, 0x4514);           /* :732 */
	for (int i = 0; i < 5; i++) {
		put(&rscc, "seq_mem_drv0", RSCC_SEQ_MEM_0_DRV0_A7 + 4 * i, sequence[i]);     /* :741-745 */
	}
	for (int i = 0; i < 5; i++) {
		if (get(&rscc, "seq_mem_drv0", RSCC_SEQ_MEM_0_DRV0_A7 + 4 * i) != sequence[i]) {
			printf("adreno7: %u: the RSC's sequencer does not keep its program\n", step);
			return false;
		}
	}

	announce("RPMh: start the GPU's PDC (its program is AOP's on the a7xx)");
	/* a6xx_gmu.c a6xx_gmu_rpmh_init, setup_pdc: */
	put(&pdc, "gpu_seq_start_addr", PDC_GPU_SEQ_START_ADDR, 0);                          /* :799 */
	put(&pdc, "gpu_enable_pdc", PDC_GPU_ENABLE_PDC, 0x80000001);                         /* :800 */
	settle();                                                                            /* "ensure no writes happen before the uCode is fully written": wmb() */
	get(&pdc, "gpu_enable_pdc", PDC_GPU_ENABLE_PDC);
	get(&rscc, "rsc_status0_drv0", RSCC_RSC_STATUS0_DRV0);
	get(&rscc, "seq_busy_drv0", RSCC_SEQ_BUSY_DRV0);
	printf("adreno7: %u: the GMU's channel to RPMh is set up\n", step);
	return true;
}

/* ---- step 14: start the GMU ---------------------------------------------------------------------------- */

/* a6xx_gmu.xml, each with its line; the values are a6xx_gmu.c a6xx_gmu_fw_start's, quoted */
#define GMU_ICACHE_CONFIG       GMU_WORD(0x1f400)       /* :60 GMU_ICACHE_CONFIG */
#define GMU_DCACHE_CONFIG       GMU_WORD(0x1f401)       /* :61 GMU_DCACHE_CONFIG */
#define GMU_SYS_BUS_CONFIG      GMU_WORD(0x1f40f)       /* :62 GMU_SYS_BUS_CONFIG */
#define GMU_CX_FAL_INTF         GMU_WORD(0x1f8f0)       /* :135 GPU_GMU_CX_GMU_CX_FAL_INTF */
#define GMU_CX_FALNEXT_INTF     GMU_WORD(0x1f8f1)       /* :137 GPU_GMU_CX_GMU_CX_FALNEXT_INTF */
#define GMU_HFI_QTBL_INFO       GMU_WORD(0x1f984)       /* :158 GMU_HFI_QTBL_INFO */
#define GMU_HFI_QTBL_ADDR       GMU_WORD(0x1f985)       /* :159 GMU_HFI_QTBL_ADDR */
#define GMU_HFI_CTRL_INIT       GMU_WORD(0x1f986)       /* :160 GMU_HFI_CTRL_INIT */
#define GMU_HOST2GMU_INTR_SET   GMU_WORD(0x1f994)       /* :168 GMU_HOST2GMU_INTR_SET */
#define GMU_GMU2HOST_INTR_CLR   GMU_WORD(0x1f991)       /* :162 GMU_GMU2HOST_INTR_CLR */
#define GMU_GMU2HOST_INTR_INFO  GMU_WORD(0x1f992)       /* :163 GMU_GMU2HOST_INTR_INFO: bit 0 a message for us; bit 23 CM3_FAULT */
#define GMU_POWER_COUNTER_ENABLE GMU_WORD(0x1f840)      /* :69 GMU_CX_GMU_POWER_COUNTER_ENABLE */
#define GMU_GENERAL_8           GMU_WORD(0x1f9cd)       /* :183 GMU_GENERAL_8 (A7XX): where the log is, and its pages - 1 */
#define GMU_GENERAL_9           GMU_WORD(0x1f9ce)       /* :184 GMU_GENERAL_9 (A7XX): how far it was written */
#define GMU_GENERAL_10          GMU_WORD(0x1f9cf)       /* :185 GMU_GENERAL_10 (A7XX): which GPU this is */
#define GMU_RSCC_CONTROL_REQ    GMU_WORD(0x23b07)       /* :235 GMU_RSCC_CONTROL_REQ */
#define GMU_AO_AHB_FENCE_CTRL   GMU_WORD(0x23b10)       /* :230 GMU_AO_AHB_FENCE_CTRL */
#define GMU_AHB_FENCE_RANGE_0   GMU_WORD(0x23b11)       /* :237 GMU_AHB_FENCE_RANGE_0 */
#define GBIF_QSB_SIDE(n)        (4 * (0x03 + (n)))      /* a6xx.xml:1275 GBIF_QSB_SIDE0 0x3c03; :1276-1278 SIDE1..3 */
#define GMU_CHIP                0x70b0000       /* a7xx_catalog.c:477 ".gmu_chipid = 0x70b0000" of the entry for 0x43030b00 (a6xx_gmu_fw_start: "if (a6xx_info->gmu_chipid) chipid = a6xx_info->gmu_chipid") */
#define GBIF_QSB_SIDE_VALUE     0x00071620      /* a7xx_catalog.c:14-19 a640_gbif ("REG_A6XX_GBIF_QSB_SIDE0, 0x00071620" ... SIDE3), which the entry names: ".gbif_cx = a640_gbif" (:476) */
#define GMU_CM3_CFG_VALUE       0x4052          /* a6xx_gmu_fw_start: gmu_write(gmu, REG_A6XX_GMU_CM3_CFG, 0x4052) */
#define GMU_BOOT_CONFIG         0x02            /* ... gmu_write(gmu, REG_A6XX_GMU_CM3_BOOT_CONFIG, 0x02) */
#define GMU_FENCE_UPPER         0x32            /* ... "fence_range_upper = 0x32; fence_range_lower = 0x8a0" for an a7xx */
#define GMU_FENCE_LOWER         0x8a0
#define GMU_CACHE_CONFIG        1               /* a6xx_gmu_power_config: SYS_BUS_CONFIG, ICACHE_CONFIG and DCACHE_CONFIG each 1 */

/* The table at the head of the message page and the three queues after it, as the vendor's driver lays them out. */
struct hfi_queue {
	uint32_t status, start, type, words, message_words, unused[5], read, write;
};
struct hfi_table {
	uint32_t version, words, first_queue, queue_words, queues, active_queues;
	struct hfi_queue queue[17];
};
#define HFI_QUEUES              3               /* 0: ours to the GMU; 1: its answers; 2: its debugging messages */
#define HFI_QUEUE_WORDS         1024
#define HFI_QUEUE_AT(n)         (((uint32_t)sizeof(struct hfi_table) + 15) / 16 * 16 + 4096 * (n))

static volatile struct hfi_table *hfi;  /* the uncached view */

static void
gmu_post_mortem(void)
{
	const volatile uint32_t *log = (const volatile uint32_t *)gmu_log.memory;

	to_memory(gmu_log.memory, gmu_log.size);
	printf("adreno7: %u: the GMU's log, written up to %#x; its first words:\n", step, rd(gmu.base + GMU_GENERAL_9));
	for (uint32_t i = 0; i < 64; i += 8) {
		printf("adreno7: %u:   %x %x %x %x %x %x %x %x\n", step, log[i], log[i + 1], log[i + 2], log[i + 3], log[i + 4],
		    log[i + 5], log[i + 6], log[i + 7]);
	}
	get(&gmu, "cm3_fw_init_result", GMU_CM3_FW_INIT_RESULT);
	get(&gmu, "gmu2host_intr_info", GMU_GMU2HOST_INTR_INFO);
	get(&gmu, "ao_host_interrupt_status", GMU_AO_HOST_INTERRUPT_STATUS);
	get(&gmu, "ahb_fence_status", GMU_AHB_FENCE_STATUS);
	get(&rscc, "rsc_status0_drv0", RSCC_RSC_STATUS0_DRV0);
	get(&rscc, "seq_busy_drv0", RSCC_SEQ_BUSY_DRV0);
	get(&gbif, "halt", GBIF_HALT);
	get(&gbif, "halt_ack", GBIF_HALT_ACK);
	get(&gpucc, "gx_gdscr", GPUCC_GX_GDSCR);
	space_faulted(&gmu_space);
}

/*
 * What Linux writes before it lets the processor go, in its order (a6xx_gmu_fw_start for the A7xx,
 * with the vendor's GBIF halt lifted as gen7_gmu_register_config does), the message table laid out
 * first; then out of reset (a6xx_gmu_start).
 */
static bool
step_gmu_start(void)
{
	static const uint8_t priority[HFI_QUEUES] = { 10, 10, 40 };
	uint32_t result = 0, mask, started;

	if (!gmu_ready() || !gmu_space_is_on || !rscc_set_up) {
		return false;
	}
	hfi = (volatile struct hfi_table *)block_uncached(&gmu_hfi);
	if (hfi == NULL) {
		printf("adreno7: %u: the message page is not in one piece\n", step);
		return false;
	}
	hfi->version = 0;
	hfi->words = sizeof(struct hfi_table) / 4;
	hfi->first_queue = 6;
	hfi->queue_words = sizeof(struct hfi_queue) / 4;
	hfi->queues = hfi->active_queues = HFI_QUEUES;
	for (unsigned i = 0; i < HFI_QUEUES; i++) {
		hfi->queue[i].start = (uint32_t)gmu_hfi.address + HFI_QUEUE_AT(i);
		hfi->queue[i].type = i | (uint32_t)priority[i] << 8;
		hfi->queue[i].words = HFI_QUEUE_WORDS;
		hfi->queue[i].read = hfi->queue[i].write = 0;
		hfi->queue[i].status = 1;
	}
	settle();

	announce("GMU: tell the GMU where things are, by its registers (a6xx_gmu_fw_start): the message table, the log, which GPU "
	    "this is; the bus interface's settings; its caches");
	safe(&gmu, "as in step 12: the GMU's registers and memory answered, the processor held in reset");
	if (get(&gmu, "cm3_sysreset", GMU_CM3_SYSRESET) != 1) {
		printf("adreno7: %u: the GMU's processor is not held in reset: not configuring it while it runs\n", step);
		return false;
	}
	put(&gmu, "cx_falnext_intf", GMU_CX_FALNEXT_INTF, 1);
	put(&gmu, "cx_fal_intf", GMU_CX_FAL_INTF, 1);
	if (get(&rscc, "rsc_status0_drv0", RSCC_RSC_STATUS0_DRV0) & RSCC_ASLEEP) {   /* a6xx_rpmh_start */
		put(&gmu, "rscc_control_req", GMU_RSCC_CONTROL_REQ, 2);
		if (!wait_for(&gmu, GMU_RSCC_CONTROL_ACK, 2, 2, 10) || !wait_for(&rscc, RSCC_SEQ_BUSY_DRV0, ~0u, 0, 10)) {
			printf("adreno7: %u: the GMU's RSC does not wake\n", step);
		}
		put(&gmu, "rscc_control_req", GMU_RSCC_CONTROL_REQ, 0);
	}
	put(&gmu, "cm3_fw_init_result", GMU_CM3_FW_INIT_RESULT, 0);            /* "Clear init result to make sure we are getting a fresh value" */
	put(&gmu, "cm3_boot_config", GMU_CM3_BOOT_CONFIG, GMU_BOOT_CONFIG);
	put(&gmu, "hfi_qtbl_addr", GMU_HFI_QTBL_ADDR, (uint32_t)gmu_hfi.address);      /* "Write the iova of the HFI table" */
	put(&gmu, "hfi_qtbl_info", GMU_HFI_QTBL_INFO, 1);
	put(&gmu, "ahb_fence_range_0", GMU_AHB_FENCE_RANGE_0, 1u << 31 | GMU_FENCE_UPPER << 18 | GMU_FENCE_LOWER);
	put(&gmu, "cm3_cfg", GMU_CM3_CFG, GMU_CM3_CFG_VALUE);
	put(&gmu, "general_10", GMU_GENERAL_10, GMU_CHIP);
	put(&gmu, "general_8", GMU_GENERAL_8, ((uint32_t)gmu_log.address & ~4095u) | (GMU_LOG_SIZE / 4096 - 1));      /* "(gmu->log.iova & GENMASK(31, 12)) | ((gmu->log.size / SZ_4K - 1) & GENMASK(7, 0))" */
	for (int i = 0; i < 4; i++) {
		put(&gbif, "qsb_side", GBIF_QSB_SIDE(i), GBIF_QSB_SIDE_VALUE);         /* "For A7x and newer, do the CX GBIF configurations before GMU wake up" */
	}
	put(&gbif, "halt", GBIF_HALT, 0);
	get(&gbif, "halt_ack", GBIF_HALT_ACK);
	put(&gmu, "sys_bus_config", GMU_SYS_BUS_CONFIG, GMU_CACHE_CONFIG);
	put(&gmu, "icache_config", GMU_ICACHE_CONFIG, GMU_CACHE_CONFIG);
	put(&gmu, "dcache_config", GMU_DCACHE_CONFIG, GMU_CACHE_CONFIG);
	put(&gmu, "gmu2host_intr_clr", GMU_GMU2HOST_INTR_CLR, 0xffffffff);

	announce("GMU: let the GMU's processor out of reset, and wait for its firmware to say it is up (a6xx_gmu_start)");
	if (rd(gmu.base + GMU_CORE_FW_VERSION) <= GMU_OLD_FIRMWARE) {
		mask = 0xffffffff;
		started = GMU_FW_RUNNING;
	} else {
		mask = GMU_STARTED_MASK;
		started = GMU_STARTED;
	}
	put(&gmu, "general_9", GMU_GENERAL_9, 0);
	gmu_runs = true;
	put(&gmu, "cm3_sysreset", GMU_CM3_SYSRESET, 0);
	for (int i = 0; i < 1000 && (result & mask) != started; i++) {
		sleep_us(100);
		result = rd(gmu.base + GMU_CM3_FW_INIT_RESULT);
	}
	get(&gmu, "cm3_fw_init_result", GMU_CM3_FW_INIT_RESULT);
	get(&gmu, "gmu2host_intr_info", GMU_GMU2HOST_INTR_INFO);
	get(&gmu, "ao_host_interrupt_status", GMU_AO_HOST_INTERRUPT_STATUS);
	get(&gmu, "hfi_ctrl_status", GMU_HFI_CTRL_STATUS);
	if (space_faulted(&gmu_space) || (result & mask) != started) {
		printf("adreno7: %u: the GMU's firmware does not come up (%#x, waiting for %#x in %#x)\n", step, result, started, mask);
		gmu_post_mortem();
		return false;
	}
	printf("adreno7: %u: THE GMU'S FIRMWARE RUNS\n", step);
	return true;
}

/* ---- step 15: the GMU's message queues ---------------------------------------------------------------- */

static bool
step_hfi_start(void)
{
	if (!gmu_ready() || !gmu_runs) {
		return false;
	}
	announce("HFI: ask the GMU to take up its message queues (a6xx_gmu.c a6xx_gmu_hfi_start: HFI_CTRL_INIT = 1, HFI_CTRL_STATUS bit 0)");
	safe(&gmu, "the firmware runs in the GMU since step 14");
	put(&gmu, "hfi_ctrl_init", GMU_HFI_CTRL_INIT, 1);
	wait_for(&gmu, GMU_HFI_CTRL_STATUS, 1, 1, 10);
	if (!(get(&gmu, "hfi_ctrl_status", GMU_HFI_CTRL_STATUS) & 1)) {
		printf("adreno7: %u: the GMU does not take up its queues\n", step);
		gmu_post_mortem();
		return false;
	}
	for (unsigned i = 0; i < HFI_QUEUES; i++) {
		printf("adreno7: %u: queue %u: status %u, at %#x, read %u, write %u\n", step, i, hfi->queue[i].status,
		    hfi->queue[i].start, hfi->queue[i].read, hfi->queue[i].write);
	}
	get(&gmu, "hfi_version_info", GMU_HFI_VERSION_INFO);
	get(&gmu, "gmu2host_intr_info", GMU_GMU2HOST_INTR_INFO);
	space_faulted(&gmu_space);
	hfi_up = true;
	printf("adreno7: %u: THE GMU HAS TAKEN UP ITS MESSAGE QUEUES\n", step);
	return true;
}

/* ---- step 16: the first messages to the GMU ---------------------------------------------------------- */

/*
 * A message is words: the first says which (bits 7:0), how many words (15:8), a request or an
 * answer (19:16), and a number (31:20) that the answer repeats in its second word; the third word
 * of an answer is the GMU's verdict, 0 for done. On the A7xx a message takes a whole number of
 * four-word slots, the rest filled with 0xfafafafa (a6xx_hfi.c, a6xx_hfi_queue_write). Linux sends
 * no "init" and no version question to an A7xx GMU: its first message is the table of speeds.
 */
/* the message numbers: a6xx_hfi.h, each with its line */
#define HFI_BW_TABLE            3               /* :135 "#define HFI_H2F_MSG_BW_TABLE 3" */
#define HFI_PERF_TABLE          4               /* :104 "#define HFI_H2F_MSG_PERF_TABLE 4" */
#define HFI_START               10              /* :204 "#define HFI_H2F_MSG_START 10" */
#define HFI_CORE_FW_START       14              /* :255 "#define HFI_H2F_MSG_CORE_FW_START 14" */
#define HFI_GX_BW_PERF_VOTE     30              /* :288 "#define HFI_H2F_MSG_GX_BW_PERF_VOTE 30" */
#define HFI_PREPARE_SLUMBER     33              /* :302 "#define HFI_H2F_MSG_PREPARE_SLUMBER 33" */
#define HFI_ERROR               100             /* :79 "#define HFI_F2H_MSG_ERROR 100" */
#define HFI_ACK                 126             /* :70 "#define HFI_F2H_MSG_ACK 126" */
#define HFI_ANSWER              1               /* :67 "#define HFI_MSG_ACK 1", in bits 19:16 */

struct hfi_perf_table {
	uint32_t header, gpu_levels, gmu_levels;
	struct {
		uint32_t vote, acd, khz;
	} gpu[16];
	struct {
		uint32_t vote, khz;
	} gmu[4];
};
struct hfi_bw_table {
	uint32_t header, levels, cnoc_commands, ddr_commands, cnoc_wait, ddr_wait;
	uint32_t cnoc_address[6], cnoc_data[2][6], ddr_address[8], ddr_data[16][8];
};

static uint32_t hfi_number;

/* Everything waiting in a queue of the GMU's; true if the answer to the message numbered `number` was among it. */
static bool
hfi_receive(unsigned which, uint32_t number, uint32_t *verdict)
{
	volatile struct hfi_queue *queue = &hfi->queue[which];
	volatile uint32_t *data = (volatile uint32_t *)((vm_offset_t)hfi + HFI_QUEUE_AT(which));
	bool answered = false;

	for (int guard = 0; guard < 64 && queue->read != queue->write; guard++) {
		uint32_t message[8] = { 0 }, at = queue->read % HFI_QUEUE_WORDS, words = data[at] >> 8 & 0xff;

		for (uint32_t i = 0; i < words; i++) {
			if (i < 8) {
				message[i] = data[at];
			}
			at = (at + 1) % HFI_QUEUE_WORDS;
		}
		queue->read = (at + 3) / 4 * 4 % HFI_QUEUE_WORDS;
		if (((message[0] & 0xff) == HFI_ACK || (message[0] >> 16 & 0xf) == HFI_ANSWER) && message[1] >> 20 == number) {
			*verdict = message[2];
			answered = true;
		} else if ((message[0] & 0xff) == HFI_ERROR) {
			printf("adreno7: %u: THE GMU REPORTS AN ERROR: code %u (%#x %#x)\n", step, message[1], message[2], message[3]);
		} else {
			printf("adreno7: %u: the GMU says (queue %u, %u words): %#x %#x %#x %#x %#x %#x %#x %#x\n", step, which, words,
			    message[0], message[1], message[2], message[3], message[4], message[5], message[6], message[7]);
		}
		if (words == 0) {
			break;
		}
	}
	return answered;
}

/* Send a message whose first word is yet to be made and wait for the GMU's verdict on it. */
static bool hfi_quiet;          /* (DCVS's votes, twenty a second: not said, nor paused for) */

static bool
hfi_send(const char *what, uint32_t id, uint32_t *message, uint32_t words)
{
	volatile struct hfi_queue *queue = &hfi->queue[0];
	volatile uint32_t *data = (volatile uint32_t *)((vm_offset_t)hfi + HFI_QUEUE_AT(0));
	uint32_t at = queue->write % HFI_QUEUE_WORDS, number = ++hfi_number % 0xfff, verdict = 0, waiting = 0;
	bool answered = false;

	message[0] = id | words << 8 | number << 20;
	if (!hfi_quiet) {
		printf("adreno7: %u: about to send the GMU %s: message %u, %u words, number %u\n", step, what, id, words, number);
		hold();
	}
	for (uint32_t i = 0; i < (words + 3) / 4 * 4; i++) {
		data[at] = i < words ? message[i] : 0xfafafafa;
		at = (at + 1) % HFI_QUEUE_WORDS;
	}
	settle();
	queue->write = at;
	settle();
	wr(gmu.base + GMU_HOST2GMU_INTR_SET, 1);
	for (int i = 0; i < 10000 && !answered; i++) {
		sleep_us(100);
		waiting = rd(gmu.base + GMU_GMU2HOST_INTR_INFO);
		if (waiting & 1) {
			wr(gmu.base + GMU_GMU2HOST_INTR_CLR, 1);
			answered = hfi_receive(1, number, &verdict);
		}
		if (waiting & (1u << 23)) {     /* the GMU's processor faulted */
			break;
		}
	}
	hfi_receive(2, ~0u, &waiting);
	if (!answered || verdict != 0) {
		printf("adreno7: %u: the GMU %s (%#x) to %s; fw_init_result %#x, gmu2host_intr_info %#x\n", step,
		    answered ? "says no" : "does not answer", verdict, what, rd(gmu.base + GMU_CM3_FW_INIT_RESULT),
		    rd(gmu.base + GMU_GMU2HOST_INTR_INFO));
		gmu_post_mortem();
		return false;
	}
	if (!hfi_quiet) {
		printf("adreno7: %u: the GMU accepts %s\n", step, what);
	}
	return true;
}

/*
 * A vote for a level of a supply, as a6xx_gmu_rpmh_arc_votes_init makes it: "votes[i] = ((pri[pindex] & 0xffff) << 16) |
 * (sindex << 8) | pindex" -- the level RPMh has at or above the one wanted (a6xx_gmu_rpmh_arc_index: "Find the first
 * index ... whose level is greater than or equal to the target"), its place in RPMh's list for the rail, and the
 * place of the level the second rail must have with it, clamped to its highest ("@clamp: ... either clamp to the
 * highest available level or fail"; the GX votes are made with clamp true). Which the second rail is, step_gmu_talk().
 */
static bool
rail_vote(uint32_t level, const uint16_t *rail, unsigned rail_levels, const uint16_t *mx, unsigned mx_levels, uint32_t *vote)
{
	unsigned at, with = 0;

	for (at = 0; at < rail_levels && rail[at] < level; at++) {
	}
	if (at == rail_levels || mx_levels == 0) {
		return false;
	}
	while (with + 1 < mx_levels && mx[with] < rail[at]) {
		with++;
	}
	*vote = (uint32_t)rail[at] << 16 | with << 8 | at;
	return true;
}

/*
 * The 3D core's speeds and the level of "gfx.lvl" each needs: the tablet's own -- its GPU node's OPP table
 * (uke_gpu_lab_opp: one table, no speed bin), each "opp-hz" with its "opp-level" -- off first and from the lowest
 * up, as Linux's table is made (a6xx_gmu.c a6xx_gmu_build_freq_table: "Set the "off" frequency": freqs[0] = 0, then
 * each OPP by dev_pm_opp_find_freq_ceil). The GMU's: dt qcom,gmu-freq-table = <0xd1cef00 0x40 0x20c85580 0x80>,
 * "220 MHz at level 64, 550 at 128". (sgpu_speed=9 is 950 MHz: fixed, for measuring the GPU at speed -- no DCVS
 * unless sgpu_dcvs=1, and no thermal limit of this driver's own. Measured on the Alldocube U880, 2026-12-09, runs 335 and
 * 336: the home screen's pages flipped by job, 950 MHz against 736: 24.3 against 22.6 frames a second while moving, the long
 * frames the same -- the lag is not the clock's.)
 */
static const struct speed {
	uint32_t khz, level;
} gpu_speeds[] = {
	{ 0, 0 },
	{ 255000, 56 },            /* opp-255000000: opp-level = <0x38> */
	{ 353000, 64 },            /* opp-353000000: <0x40> */
	{ 500000, 128 },           /* opp-500000000: <0x80> */
	{ 633000, 192 },           /* opp-633000000: <0xc0> */
	{ 684000, 224 },           /* opp-684000000: <0xe0> */
	{ 736000, 256 },           /* opp-736000000: <0x100> */
	{ 835000, 320 },           /* opp-835000000: <0x140> */
	{ 900000, 384 },           /* opp-900000000: <0x180> */
	{ 950000, 400 },           /* opp-950000000: <0x190> */
}, gmu_speeds[] = { { 0, 0 }, { 220000, 64 }, { 550000, 128 } };
#define GPU_SPEEDS              (sizeof(gpu_speeds) / sizeof(gpu_speeds[0]))
#define GMU_SPEEDS              (sizeof(gmu_speeds) / sizeof(gmu_speeds[0]))
static uint32_t speed_index = 1;        /* boot-arg sgpu_speed=N: gpu_speeds[N] (default: the lowest) */

/*
 * a6xx_hfi_start for an a7xx (a6xx_hfi.c), then a6xx_gmu_set_initial_freq: the table of speeds, the table of bus votes,
 * -- there the feature messages: ACD, CLX, IFPC and the thin-memory one, each only if the GPU has it (a6xx_hfi_enable_*):
 * none is sent here, as by the reference: for this GPU Linux would send IFPC's alone (ADRENO_QUIRK_IFPC), which lets
 * the core collapse between frames and restores it from a list of registers (CP_ME_INIT's last word); with nothing sent
 * the core keeps its power while it is kept (step 17's request is never given back), and needs no list -- then "start
 * the core firmware", then "start".
 */
static bool
step_gmu_talk(void)
{
	static struct hfi_perf_table perf;
	static struct hfi_bw_table bw;
	uint32_t core_start[2] = { 0, 0 }, start[1] = { 0 }, vote[4] = { 0, 1, 0, 0 };
	uint16_t gfx[16], cx[16], mx[16], gmxc[16], unused[16];
	unsigned gfx_levels, cx_levels, mx_levels, gmxc_levels, n;
	const uint16_t *gx_second;
	unsigned gx_second_levels;
	const char *gx_second_name;

	if (!gmu_ready() || !hfi_up) {
		return false;
	}
	announce("HFI: make the GMU's tables: speeds with the supply levels they need, bus votes");
	safe(&cmd_db_block, "memory the boot loader left (step 1)");
	if (!rpmh_resource("gfx.lvl", gfx, &gfx_levels) || !rpmh_resource("cx.lvl", cx, &cx_levels) ||
	    !rpmh_resource("mx.lvl", mx, &mx_levels)) {
		printf("adreno7: %u: RPMh's list lacks one of the rails\n", step);
		return false;
	}
	/* a6xx_gmu_rpmh_votes_init: "If GMxC is present, prefer that as secondary rail for GX votes"; the CX votes take "mx.lvl" */
	if (rpmh_resource("gmxc.lvl", gmxc, &gmxc_levels) != 0 && gmxc_levels != 0) {
		gx_second = gmxc, gx_second_levels = gmxc_levels, gx_second_name = "gmxc.lvl";
	} else {
		gx_second = mx, gx_second_levels = mx_levels, gx_second_name = "mx.lvl";
	}
	printf("adreno7: %u: the 3D core's votes name \"%s\" as their second rail, the GMU's \"mx.lvl\"\n", step, gx_second_name);
	perf.gpu_levels = GPU_SPEEDS;
	for (unsigned i = 0; i < GPU_SPEEDS; i++) {
		perf.gpu[i].khz = gpu_speeds[i].khz;
		perf.gpu[i].acd = 0xffffffff;           /* a6xx_hfi_send_perf_table: "msg.gx_votes[i].acd = 0xffffffff" */
		if (!rail_vote(gpu_speeds[i].level, gfx, gfx_levels, gx_second, gx_second_levels, &perf.gpu[i].vote)) {
			printf("adreno7: %u: RPMh has no level %u for the 3D core's rail\n", step, gpu_speeds[i].level);
			return false;
		}
		printf("adreno7: %u: speed %u: %u MHz, vote %#x\n", step, i, perf.gpu[i].khz / 1000, perf.gpu[i].vote);
	}
	perf.gmu_levels = GMU_SPEEDS;
	for (unsigned i = 0; i < GMU_SPEEDS; i++) {
		perf.gmu[i].khz = gmu_speeds[i].khz;
		if (!rail_vote(gmu_speeds[i].level, cx, cx_levels, mx, mx_levels, &perf.gmu[i].vote)) {
			printf("adreno7: %u: RPMh has no level %u for CX\n", step, gmu_speeds[i].level);
			return false;
		}
		printf("adreno7: %u: the GMU's speed %u: %u MHz, vote %#x\n", step, i, perf.gmu[i].khz / 1000, perf.gmu[i].vote);
	}

	/*
	 * One level, every vote "off", as a740_build_bw_table has it (a6xx_hfi.c: "msg->bw_level_num = 1", and its own
	 * "TODO: add a proper dvfs table"): the GMU only has to know the resources -- the three BCMs of this GPU's catalog entry
	 * (a7xx_catalog.c: "SH0", "MC0", "ACV") and the CX side's CN0 ("used on all targets"). Linux, having the OPP
	 * table's bandwidths and more than one level, would send those levels instead (a6xx_generate_bw_table).
	 */
	bw.levels = 1;
	bw.ddr_commands = 3;
	bw.ddr_wait = 7;                            /* a740_build_bw_table: msg->ddr_wait_bitmask = 0x7 */
	bw.ddr_address[0] = rpmh_resource("SH0", unused, &n);
	bw.ddr_address[1] = rpmh_resource("MC0", unused, &n);
	bw.ddr_address[2] = rpmh_resource("ACV", unused, &n);
	bw.ddr_data[0][0] = bw.ddr_data[0][1] = bw.ddr_data[0][2] = 0x40000000;
	bw.cnoc_commands = 1;
	bw.cnoc_wait = 1;
	bw.cnoc_address[0] = rpmh_resource("CN0", unused, &n);
	bw.cnoc_data[0][0] = 0x40000000;
	bw.cnoc_data[1][0] = 0x60000001;
	printf("adreno7: %u: RPMh's bus resources: SH0 %#x, MC0 %#x, ACV %#x, CN0 %#x\n", step, bw.ddr_address[0], bw.ddr_address[1],
	    bw.ddr_address[2], bw.cnoc_address[0]);
	if (bw.ddr_address[0] == 0 || bw.ddr_address[1] == 0 || bw.ddr_address[2] == 0 || bw.cnoc_address[0] == 0) {
		return false;
	}

	announce("HFI: send the GMU its tables, \"start the core firmware\" and \"start\" (a6xx_hfi_start's order for an a7xx)");
	safe(&gmu, "the GMU's firmware runs and took up its queues (steps 14 and 15)");
	gmu_started = true;                     /* told to start: told to slumber at the end */
	if (!hfi_send("the table of speeds", HFI_PERF_TABLE, &perf.header, sizeof(perf) / 4) ||
	    !hfi_send("the table of bus votes", HFI_BW_TABLE, &bw.header, sizeof(bw) / 4) ||
	    !hfi_send("\"start the core firmware\"", HFI_CORE_FW_START, core_start, 2) ||
	    !hfi_send("\"start\"", HFI_START, start, 1)) {
		return false;
	}

	announce("HFI: tell the GMU the 3D core's speed wanted (a6xx_hfi_set_freq: a blocking vote -- speed, bus level 0)");
	vote[2] = speed_index;
	printf("adreno7: %u: speed %u: %u MHz\n", step, speed_index, gpu_speeds[speed_index].khz / 1000);
	if (!hfi_send("the speed wanted", HFI_GX_BW_PERF_VOTE, vote, 4)) {
		return false;
	}
	if (space_faulted(&gmu_space)) {
		return false;
	}
	printf("adreno7: %u: THE GMU HAS ITS TABLES AND IS STARTED\n", step);
	return true;
}

/* ---- step 17: the 3D core powered ------------------------------------------------------------------------ */

/*
 * What Linux's a6xx_hw_init asks first: "keep the 3D core up for us" (a6xx_gmu_set_oob, GPU_SET:
 * bit 30 of host2gmu_intr_set; granted by bit 31 of gmu2host_intr_info). The GMU then votes for the
 * 3D core's rail in RPMh, switches its power on and starts its clock; sptprac_pwr_clk_status says
 * (A7xx: bit 0 the switch off, bit 1 the clock off). Only then are its registers read.
 */
static struct block gpu = { "gpu", 0x03d00000, 0x40000 };      /* dt: "kgsl_3d0_reg_memory", 0x3d00000 0x40000; a6xx.xml counts words from here */
#define GPU_WORD(n)             (4u * (n))
#define RBBM_CLOCK_CNTL         GPU_WORD(0x00ae) /* a6xx.xml:816 RBBM_CLOCK_CNTL (A6XX-A7XX) */
#define RBBM_INT_0_STATUS       GPU_WORD(0x0201) /* :552 RBBM_INT_0_STATUS */
#define RBBM_STATUS             GPU_WORD(0x0210) /* :554 RBBM_STATUS */
#define CP_RB_BASE              GPU_WORD(0x0800) /* :147 CP_RB_BASE (a 64-bit register) */
#define CP_SQE_INSTR_BASE       GPU_WORD(0x0830) /* :199 CP_SQE_INSTR_BASE (A6XX-A7XX); the A8XX's is 0x0816 */
#define CP_ALWAYS_ON_COUNTER    GPU_WORD(0x0980) /* :452 CP_ALWAYS_ON_COUNTER (A6XX-A7XX); the A8XX's is 0x08e7 */
#define GMU_CORE_REQUEST        (1u << 30)      /* a6xx_gmu.c a6xx_gmu_oob_bits[GMU_OOB_GPU_SET]: ".set_new = 30" */
#define GMU_CORE_GRANTED        (1u << 31)      /* ... ".ack_new = 31", of gmu2host_intr_info */
#define GMU_CORE_RELEASE        (1u << 31)      /* ... ".clear_new = 31", of host2gmu_intr_set */
#define GX_OFF_BITS             3u              /* a6xx_gmu.xml:108 GMU_SPTPRAC_PWR_CLK_STATUS (A7XX): GX_HM_GDSC_POWER_OFF pos 0, GX_HM_CLK_OFF pos 1 */

static bool
step_core_power(void)
{
	uint32_t granted = 0, before, counted;
	uint64_t start, nanos;

	if (!gmu_ready() || !gmu_started) {
		return false;
	}
	announce("GMU: ask the GMU to power the 3D core and keep it powered (\"GPU_SET\": its rail, clock and bus votes in RPMh are the GMU's to make)");
	safe(&gmu, "the GMU's firmware runs and is started (steps 14 to 16)");
	get(&gmu, "sptprac_pwr_clk_status", GMU_SPTPRAC_PWR_CLK_STATUS);
	get(&gpucc, "gx_gdscr", GPUCC_GX_GDSCR);
	core_asked = true;                      /* asked for, at least: to be given back */
	put(&gmu, "host2gmu_intr_set", GMU_HOST2GMU_INTR_SET, GMU_CORE_REQUEST);
	for (int i = 0; i < 1000 && !(granted & GMU_CORE_GRANTED); i++) {
		sleep_us(100);
		granted = rd(gmu.base + GMU_GMU2HOST_INTR_INFO);
	}
	put(&gmu, "gmu2host_intr_clr", GMU_GMU2HOST_INTR_CLR, GMU_CORE_GRANTED);
	get(&gmu, "sptprac_pwr_clk_status", GMU_SPTPRAC_PWR_CLK_STATUS);
	get(&gpucc, "gx_gdscr", GPUCC_GX_GDSCR);
	hfi_receive(2, ~0u, &before);
	if (!(granted & GMU_CORE_GRANTED) || (rd(gmu.base + GMU_SPTPRAC_PWR_CLK_STATUS) & GX_OFF_BITS) != 0) {
		printf("adreno7: %u: the GMU does not power the 3D core (gmu2host_intr_info %#x, fw_init_result %#x)\n", step,
		    granted, rd(gmu.base + GMU_CM3_FW_INIT_RESULT));
		gmu_post_mortem();
		return false;
	}
	printf("adreno7: %u: the GMU says the 3D core has power and its clock runs\n", step);

	announce("read registers of the 3D core itself: the first time it has power");
	safe(&gpu, "the GMU said so: sptprac_pwr_clk_status bits 0 and 1 (the switch off, the clock off) are clear, and gpu_cc_gx_gdsc reads on");
	get(&gpu, "rbbm_status", RBBM_STATUS);
	get(&gpu, "rbbm_int_0_status", RBBM_INT_0_STATUS);
	get(&gpu, "rbbm_clock_cntl", RBBM_CLOCK_CNTL);
	get(&gpu, "cp_rb_base", CP_RB_BASE);
	get(&gpu, "cp_sqe_instr_base", CP_SQE_INSTR_BASE);
	get(&gpu, "cp_always_on_counter", CP_ALWAYS_ON_COUNTER);
	start = mach_absolute_time();
	before = rd(gpu.base + CP_ALWAYS_ON_COUNTER);
	sleep_ms(10);
	counted = rd(gpu.base + CP_ALWAYS_ON_COUNTER) - before;
	absolutetime_to_nanoseconds(mach_absolute_time() - start, &nanos);
	counted = nanos ? (uint32_t)((uint64_t)counted * NSEC_PER_SEC / nanos) : 0;
	printf("adreno7: %u: the 3D core's always-on counter: %u Hz, %s\n", step, counted, crystal(counted));
	if (space_faulted(&gmu_space)) {
		return false;
	}
	printf("adreno7: %u: %s\n", step, counted > 18000000 && counted < 20500000 ? "THE 3D CORE HAS POWER AND ANSWERS" :
	    "the 3D core's registers can be read, but its counter does not count the crystal");
	core_is_on = true;
	return true;
}
/* ---- step 18: the 3D core's memory and its microcode -------------------------------------------------------- */

/*
 * The 3D core takes its orders as words in a ring of memory, which a small processor inside it
 * ("SQE", with microcode of its own: gen71100_sqe.fw, the file's first word not part of it) reads
 * up to where a register says we have written. On the a7xx that microcode runs three command
 * processors: BR (the one the ring feeds), BV (visibility) and LPAC. Like the GMU the core reaches
 * memory through the SMMU: stream 0 (dt: gfx3d_user, "iommus = <0x1c2 0x00 0x00>"), which this sends
 * through context 0, with tables of ours that hold the ring, the microcode and a page the core writes
 * back to. The tablet's tree gives the GPU no other stream (2 is the secure world's); an A750's tree
 * gives it LPAC's, 1, and the reference maps it through the core's context too -- on its first phone
 * (an A6xx) one with nothing set up for it reset the moment the command processor was started, as LPAC
 * fetches its part of the microcode at once (board/adreno.c). What is done with stream 1 here is
 * boot-arg sgpu_stream1=N: 0 nothing (the tree's way, the default), 1 through context 0 (the
 * reference's), 2 an empty context of its own, to see what it asks for.
 * The addresses are above the GMEM range (UCHE_GMEM_RANGE, 16M to 17M + 512K, step 20): what the
 * core reaches there is its on-chip memory, not ours.
 */
#define CORE_STREAM             0               /* dt: gfx3d_user */
#define CORE_MATCH              0
#define LPAC_STREAM             1
#define LPAC_MATCH              2               /* (1 is the GMU's) */
#define SECOND_CONTEXT          2               /* sgpu_stream1=2: an empty context of its own (0 is the core's, 1 the GMU's) */
/*
 * The 3D core's pages: inner shareable, and unprivileged; uncached -- the core reaches memory past every cache of
 * the processor's, so what the processor wrote is pushed out for it before each submission (BoardGPU.cpp, submit()).
 * Boot-arg gpu_coherent=N: with 1 the core's pages are cacheable as well (memory attribute 1 of the MAIR, write-back,
 * the attribute Linux's msm driver gives the buffers it maps cached): the core's accesses then go through the system
 * cache, as the K90 reference maps its A830's (its release's command line has gpu_coherent=1, and nothing is
 * pushed out per submission); with 2 the service pushes nothing out of the processor's cache either (BoardGPU.cpp).
 * Whether this SoC's system cache keeps the processor's caches whole with the core's writes is the picture's to say: with 2 it
 * did not (run 234, 2026-12-08: the pages outer shareable, as every page of the core's is here).
 * Boot-arg gpu_coherent=3 (2026-12-17): Linux's way for the buffers it has
 * cached coherent -- ADRENO_QUIRK_HAS_CACHED_COHERENT of this GPU's entry in a7xx_catalog.c, msm_gem.c's IOMMU_CACHE, which
 * io-pgtable-arm.c makes memory attribute 1 and INNER shareable --: the pages cacheable and inner shareable, and the service
 * pushes nothing out (BoardGPU.cpp reads 3 as 2). With gpu_cached=1 beside it, the buffers are ordinary cached memory and
 * nothing is ever pushed out of the processor's cache for the core: coherent, if the SoC is.
 */
static uint64_t gCorePTE = PTE_GMU | PTE_UNPRIVILEGED;     /* PTE_CORE as the boot arguments leave it */
#define PTE_CORE                gCorePTE
#define PTE_READ_ONLY           (1ull << 7)     /* Linux gives the core its microcode so (MSM_BO_GPU_READONLY) */
#define CORE_RING_ADDRESS       0x40000000u
#define CORE_RING_SIZE          0x8000u         /* Linux's (msm_gpu.h: "#define MSM_GPU_RINGBUFFER_SZ SZ_32K"): 8192 words */
#define CORE_SQE_ADDRESS        0x40100000u
#define CORE_SQE_MOST           0x100000u
#define CORE_SCRATCH_ADDRESS    0x40200000u
#define SCRATCH_WORD            0x000           /* of the scratch page: what step 21 has the core write */
#define SCRATCH_RPTR            0x100           /* ... where the core says how far it has read the ring (BR) */
#define SCRATCH_BV_RPTR         0x108           /* ... and BV */
#define SMMU_SCTLR_SERVE_AFTER_FAULT (1u << 8)  /* arm-smmu-qcom.c qcom_adreno_smmu_write_sctlr: ARM_SMMU_SCTLR_HUPCF -- "On the GPU device we want to process subsequent transactions after a fault to keep the GPU from hanging" */

static struct gpu_space core_space = { .name = "the 3D core", .context = 0, .control = SMMU_SCTLR_SERVE_AFTER_FAULT };
/* sgpu_stream1=2: the second stream gets a context of its own with nothing in it */
static struct gpu_space second_space = { .name = "the 3D core's second stream", .context = SECOND_CONTEXT, .control = SMMU_SCTLR_SERVE_AFTER_FAULT };
static struct gpu_block core_ring, core_sqe, core_scratch;
static bool lpac_stream_is_on, second_space_is_on;
static uint32_t stream1;                        /* boot-arg sgpu_stream1=N */
#define RING_WORDS              (CORE_RING_SIZE / 4)
static uint32_t ring_at;                /* where the next word goes: the ring goes round */
static uint32_t ring_sent;              /* up to where the core has been told to read */

/* One more stream through a context that is on. */
static bool
space_stream(struct gpu_space *space, uint32_t match, uint32_t stream)
{
	put(&smmu, "s2cr", SMMU_S2CR(match), space->context);
	put(&smmu, "smr", SMMU_SMR(match), SMMU_SMR_VALID | SMMU_STREAM_MASK << 16 | stream);
	if (get(&smmu, "smr", SMMU_SMR(match)) != (SMMU_SMR_VALID | SMMU_STREAM_MASK << 16 | stream) ||
	    (get(&smmu, "s2cr", SMMU_S2CR(match)) & 0x300ff) != space->context) {
		printf("adreno7: %u: the SMMU did not take what was written: stream %u is not going through context %u\n", step,
		    stream, space->context);
		return false;
	}
	printf("adreno7: %u: stream %u goes through context %u too\n", step, stream, space->context);
	return true;
}

static void
put64(struct block *b, const char *name, uint32_t offset, uint64_t value)
{
	put(b, name, offset, (uint32_t)value);
	put(b, name, offset + 4, (uint32_t)(value >> 32));
}

static bool
step_core_space(void)
{
	const uint8_t *microcode;
	uint64_t size = 0;
	uint32_t first[2];

	if (!smmu_ready() || !core_is_on) {
		return false;
	}
	announce("SMMU: make the 3D core's memory: its ring, its microcode (fw/gen71100_sqe.fw), a page for what it writes back");
	microcode = image_file("fw", "gen71100_sqe.fw", &size);          /* a7xx_catalog.c: "[ADRENO_FW_SQE] = "gen71100_sqe.fw"" */
	if (microcode == NULL) {
		return false;
	}
	if (size < 8 || size - 4 > CORE_SQE_MOST) {
		printf("adreno7: %u: %llu bytes is not the size of such microcode\n", step, size);
		return false;
	}
	memcpy(first, microcode, sizeof(first));
	printf("adreno7: %u: the microcode's first words: %#x (not loaded), %#x\n", step, first[0], first[1]);
	if (!block_new(&core_space, &core_ring, CORE_RING_ADDRESS, CORE_RING_SIZE, PTE_CORE) ||
	    !block_new(&core_space, &core_sqe, CORE_SQE_ADDRESS, (uint32_t)size - 4, PTE_CORE | PTE_READ_ONLY) ||
	    !block_new(&core_space, &core_scratch, CORE_SCRATCH_ADDRESS, 4096, PTE_CORE)) {
		return false;
	}
	memcpy((void *)core_sqe.memory, microcode + 4, size - 4);
	to_memory(core_sqe.memory, core_sqe.size);
	printf("adreno7: %u: %u page tables for the 3D core\n", step, core_space.table_count);

	printf("adreno7: step %u: SMMU: give context 0 these tables and send the 3D core's requests (stream 0) through it\n", step);
	announce(stream1 == 0 ? "the second stream: nothing (sgpu_stream1=0, as the tablet's tree has it)" : stream1 == 1 ?
	    "the second stream: through context 0 too (sgpu_stream1=1)" : "the second stream: an empty context of its own (sgpu_stream1=2)");
	safe(&smmu, "the SMMU's registers answered in steps 8 and 9 (the CX half's power and clock, steps 4 and 5)");
	if (!smmu_layout()) {
		return false;
	}
	if (stream1 == 2 && (get(&smmu, "cbar 2", smmu_page + SMMU_CBAR(SECOND_CONTEXT)) & 0x30000) != 0) {
		printf("adreno7: %u: context %u is set up already (its CBAR): not taken for the second stream\n", step,
		    SECOND_CONTEXT);
		return false;
	}
	core_space_is_on = true;        /* whatever of it has been written by the time something fails is taken back */
	if (!space_on(&core_space, CORE_MATCH, CORE_STREAM)) {
		return false;
	}
	if (stream1 == 1) {
		lpac_stream_is_on = true;
		if (!space_stream(&core_space, LPAC_MATCH, LPAC_STREAM)) {
			return false;
		}
	} else if (stream1 == 2) {
		if ((second_space.root = space_new_table(&second_space)) == NULL) {
			printf("adreno7: %u: no memory for the second stream's tables\n", step);
			return false;
		}
		second_space_is_on = true;
		if (!space_on(&second_space, LPAC_MATCH, LPAC_STREAM)) {
			return false;
		}
	}
	get(&gpu, "rbbm_status", RBBM_STATUS);
	if (space_faulted(&core_space) || (second_space_is_on && space_faulted(&second_space))) {
		return false;
	}
	return true;
}

/* ---- step 19: the zap shader -------------------------------------------------------------------------------- */

/*
 * The 3D core comes out of reset in "secure" mode, and on a phone only TrustZone lets it out: it
 * does when handed the vendor's signed zap shader (image 13) to authenticate, and the core asks
 * the shader when told to leave secure mode (step 21). What Linux does for it (adreno_gpu.c:
 * zap_shader_load_mdt; mdt_loader.c: qcom_mdt_pas_init, qcom_mdt_load; qcom_scm.c), from a
 * single file, an .mbn: TrustZone is given the ELF header with its table of segments followed
 * by the segment of hashes and certificates (qcom_mdt_read_metadata), in memory of ours in one
 * piece, which it then protects while it works (so it is not touched again, and never freed);
 * then where the image will be, if it can go anywhere (relocatable); the image's segments are
 * put there; and TrustZone is asked to authenticate and run it. The place is the memory the
 * device tree reserves for it (the zap-shader node's memory-region): the tablet's dt has
 * gpu_microcode_region@9899a000, two pages (the mainline port's sm7675-xiaomi-uke.dts has the same). The tablet's
 * file, gen71100_zap.mbn (12088 bytes), is one relocatable segment of 0x3f4 bytes and 0xf38 of hashes. Linux loads
 * the shader after the command processor is started, the vendor's driver before (gen7_rb_start:
 * gen7_microcode_load); as on the reference, the vendor's order is kept.
 * Our kernels come and go without the tablet restarting, so a kernel leaves no zap shader behind
 * (gmu_stop()), and to be sure, the same request is made here first: TrustZone answers it with
 * success whether it had a shader or not. Should it refuse that and then refuse the header too,
 * that is taken to mean that it keeps one from before: it is used as it is, and nothing is
 * written. Having given up what it had, a refusal is a refusal.
 */
#define PAS_GPU                 13              /* a6xx_gpu.c: "#define GPU_PAS_ID 13" (a6xx_zap_shader_init: adreno_zap_shader_load(gpu, GPU_PAS_ID)); the PAS calls' numbers are board/scm.h's */
#define ZAP_MEMORY              0x9899a000ull   /* dt: reserved-memory gpu_microcode_region@9899a000, "no-map", 0x9899a000 0x2000 -- the zap-shader node's memory-region */
#define ZAP_MEMORY_SIZE         0x2000u
#define ELF_PT_LOAD             1
#define MDT_TYPE_MASK           (7u << 24)      /* include/linux/soc/qcom/mdt_loader.h: "#define QCOM_MDT_TYPE_MASK (7 << 24)" */
#define MDT_TYPE_HASH           (2u << 24)      /* ... "#define QCOM_MDT_TYPE_HASH (2 << 24)" */
#define MDT_RELOCATABLE         (1u << 27)      /* ... "#define QCOM_MDT_RELOCATABLE BIT(27)" */

struct elf32_segment {
	uint32_t type, offset, vaddr, paddr, file_size, memory_size, flags, align;
};
static struct block zap_memory_block = { "the zap shader's memory", ZAP_MEMORY, ZAP_MEMORY_SIZE };

/* What the .mbn holds, as read and checked once. */
static struct {
	const uint8_t *file;
	uint64_t size;
	uint32_t table, segments;       /* where the table of segments is in the file, and how many */
	uint32_t header_size, hash_offset, hash_size;
	uint32_t lowest, highest;       /* the image's addresses: the lowest, and the end of the highest, a page further */
	bool relocatable;
} zap;

static void
zap_segment(unsigned i, struct elf32_segment *segment)
{
	memcpy(segment, zap.file + zap.table + i * sizeof(*segment), sizeof(*segment));
}

static bool
zap_loadable(const struct elf32_segment *segment)
{
	return segment->type == ELF_PT_LOAD && (segment->flags & MDT_TYPE_MASK) != MDT_TYPE_HASH && segment->memory_size != 0;
}

/* A 32-bit ELF of the kind mdt_loader.c takes, its hashes in it, and an image that fits the reserved memory. */
static bool
zap_read(void)
{
	struct elf32_segment segment;
	uint16_t entry_size = 0, count = 0;
	uint32_t hash = 0;

	zap.file = image_file("fw", "gen71100_zap.mbn", &zap.size);          /* a7xx_catalog.c: ".zapfw = "gen71100_zap.mbn"" */
	if (zap.file == NULL) {
		return false;
	}
	if (zap.size >= 52) {
		memcpy(&zap.table, zap.file + 28, sizeof(zap.table));
		memcpy(&entry_size, zap.file + 42, sizeof(entry_size));
		memcpy(&count, zap.file + 44, sizeof(count));
	}
	zap.segments = count;
	if (zap.size < 52 || memcmp(zap.file, "\177ELF\1", 5) != 0 || entry_size != sizeof(segment) || count < 2 ||
	    (uint64_t)zap.table + count * sizeof(segment) > zap.size) {
		printf("adreno7: %u: not a 32-bit ELF with a table of segments (%02x %02x %02x %02x %02x, %u segments of %u bytes)\n",
		    step, zap.file[0], zap.file[1], zap.file[2], zap.file[3], zap.file[4], count, entry_size);
		return false;
	}
	zap.lowest = ~0u;
	zap.highest = 0;
	zap.relocatable = false;
	for (unsigned i = 0; i < count; i++) {
		zap_segment(i, &segment);
		printf("adreno7: %u: segment %u: type %u, flags %#x, at %#x, %#x bytes of %#x in the file from %#x\n", step, i,
		    segment.type, segment.flags, segment.paddr, segment.memory_size, segment.file_size, segment.offset);
		if (i > 0 && hash == 0 && (segment.flags & MDT_TYPE_MASK) == MDT_TYPE_HASH) {
			hash = i;
		}
		if (!zap_loadable(&segment)) {
			continue;
		}
		if ((uint64_t)segment.offset + segment.file_size > zap.size || segment.file_size > segment.memory_size) {
			printf("adreno7: %u: segment %u is not all in the file: an image in several files is not taken here\n", step, i);
			return false;
		}
		zap.relocatable |= (segment.flags & MDT_RELOCATABLE) != 0;
		if (segment.paddr < zap.lowest) {
			zap.lowest = segment.paddr;
		}
		if (segment.paddr + segment.memory_size > zap.highest) {
			zap.highest = (segment.paddr + segment.memory_size + 4095) & ~4095u;
		}
	}
	zap_segment(0, &segment);
	zap.header_size = segment.file_size;
	if (segment.type == ELF_PT_LOAD || hash == 0 || zap.lowest >= zap.highest) {
		printf("adreno7: %u: not the layout of a signed image (first segment type %u, hashes in segment %u, nothing to load: %u)\n",
		    step, segment.type, hash, zap.lowest >= zap.highest);
		return false;
	}
	zap_segment(hash, &segment);
	zap.hash_size = segment.file_size;
	zap.hash_offset = zap.header_size + (uint64_t)zap.hash_size == zap.size ? zap.header_size : segment.offset;
	if ((uint64_t)zap.hash_offset + zap.hash_size > zap.size || zap.header_size > zap.size) {
		printf("adreno7: %u: the hashes are not in the file\n", step);
		return false;
	}
	if (zap.highest - zap.lowest > ZAP_MEMORY_SIZE ||
	    (!zap.relocatable && (zap.lowest < ZAP_MEMORY || zap.highest > ZAP_MEMORY + ZAP_MEMORY_SIZE))) {
		printf("adreno7: %u: the image (%#x..%#x, %s) does not fit the memory reserved for it (%#llx, %#x bytes)\n", step,
		    zap.lowest, zap.highest - 1, zap.relocatable ? "relocatable" : "at its own address", ZAP_MEMORY, ZAP_MEMORY_SIZE);
		return false;
	}
	printf("adreno7: %u: an image of %#x bytes, %s; its header %u bytes, its hashes %u from %#x\n", step,
	    zap.highest - zap.lowest, zap.relocatable ? "relocatable" : "at its own address", zap.header_size, zap.hash_size,
	    zap.hash_offset);
	return true;
}

/* The header and the hashes, one after the other, in memory of ours in one piece; where that is. */
static bool
zap_metadata(uint64_t *phys)
{
	uint32_t size = zap.header_size + zap.hash_size;
	vm_offset_t memory = 0;

	if (kmem_alloc(kernel_map, &memory, round_page(size), KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		printf("adreno7: %u: no memory\n", step);
		return false;
	}
	for (uint32_t offset = 0; offset < size; offset += 4096) {
		if (kvtophys(memory + offset) != kvtophys(memory) + offset) {
			printf("adreno7: %u: the %u bytes for TrustZone are not in one piece of memory\n", step, size);
			return false;
		}
	}
	memcpy((void *)memory, zap.file, zap.header_size);
	memcpy((void *)(memory + zap.header_size), zap.file + zap.hash_offset, zap.hash_size);
	to_memory(memory, size);                /* TrustZone reads memory, not this processor's cache */
	*phys = kvtophys(memory);
	return true;
}

/* TrustZone is to give the zap shader up, and its memory with it. */
static bool
zap_unload(void)
{
	uint64_t answer = ~0ull;

	return scm("to give up the zap shader", SCM_64 | SCM_SIP | SCM_PAS_SHUTDOWN, PAS_GPU, &answer) == 0 && answer == 0;
}

static bool
step_zap_load(void)
{
	struct elf32_segment segment;
	volatile uint8_t *memory;
	uint64_t metadata = 0, answer = ~0ull, base;
	bool given_up;

	if (!gmu_ready() || !core_is_on) {
		return false;
	}
	announce("TRUSTZONE: find the zap shader, fw/gen71100_zap.mbn (the tablet's own: signed with the vendor's key), and read its segments");
	safe(&gpu, "the 3D core has power since step 17");
	if (!zap_read()) {
		return false;
	}

	announce("TRUSTZONE: ask it to give up a zap shader that a kernel before this one may have left");
	given_up = zap_unload();
	printf("adreno7: %u: %s\n", step, given_up ? "TrustZone has given up what it had (it says so with none, too)" :
	    "TRUSTZONE DOES NOT GIVE IT UP: the next answer tells whether it keeps one");

	announce("TRUSTZONE: hand it the zap shader's header and hashes, tell it where the image goes, put the image there, and "
	    "ask it to authenticate and run it");
	safe(&zap_memory_block, "it is the memory the device tree reserves for the zap shader, looked at only after TrustZone has "
	    "said it is not its own");
	if (!zap_metadata(&metadata)) {
		return false;
	}
	if (scm_call("to take the zap shader's signature", SCM_64 | SCM_SIP | SCM_PAS_INIT_IMAGE, SCM_VALUE_AND_BUFFER,
	    PAS_GPU, metadata, 0, &answer) != 0 || answer != 0) {
		if (!given_up) {
			printf("adreno7: %u: TrustZone does not take the signature either (%#llx): TAKEN TO MEAN THAT IT KEEPS A ZAP "
			    "SHADER FROM BEFORE, which is used as it is\n", step, answer);
			zap_is_loaded = true;
			return true;
		}
		printf("adreno7: %u: TrustZone does not take the zap shader's signature (%#llx)\n", step, answer);
		return false;
	}
	if (zap.relocatable && (scm_call("where the image will be", SCM_64 | SCM_SIP | SCM_PAS_MEM_SETUP, SCM_THREE_VALUES,
	    PAS_GPU, ZAP_MEMORY, zap.highest - zap.lowest, &answer) != 0 || answer != 0)) {
		printf("adreno7: %u: TrustZone does not take the place (%#llx): nothing written there\n", step, answer);
		return false;
	}
	base = zap.relocatable ? zap.lowest : ZAP_MEMORY;      /* mdt_loader.c qcom_mdt_load_no_init: "The image is relocatable, so offset each segment based on the lowest segment address" */
	/* (the memory is looked at only now: TrustZone has just said that it is not its own) */
	memory = (volatile uint8_t *)ml_io_map_wcomb(ZAP_MEMORY, ZAP_MEMORY_SIZE);
	printf("adreno7: %u: the reserved memory begins %02x %02x %02x %02x\n", step, memory[0], memory[1], memory[2], memory[3]);
	printf("adreno7: %u: about to write the image's %#x bytes at %#llx\n", step, zap.highest - zap.lowest, ZAP_MEMORY);
	hold();
	for (unsigned i = 0; i < zap.segments; i++) {
		zap_segment(i, &segment);
		if (!zap_loadable(&segment)) {
			continue;
		}
		for (uint32_t b = 0; b < segment.memory_size; b++) {
			memory[segment.paddr - base + b] = b < segment.file_size ? zap.file[segment.offset + b] : 0;
		}
	}
	settle();
	if (scm("to authenticate the zap shader and run it", SCM_64 | SCM_SIP | SCM_PAS_AUTH_AND_RESET, PAS_GPU, &answer) != 0 ||
	    answer != 0) {
		printf("adreno7: %u: TrustZone does not authenticate the zap shader (%#llx)\n", step, answer);
		return false;
	}
	printf("adreno7: %u: TRUSTZONE HAS AUTHENTICATED AND STARTED THE ZAP SHADER\n", step);
	zap_is_loaded = true;
	return true;
}

/* ---- step 20: the 3D core's registers, its command processor started, its first commands ------------------- */

/*
 * What Linux's a6xx_gpu.c hw_init writes for an a7xx before it starts the command processor, in
 * its order, less what only matters once the core draws: clock gating (a6xx_set_hwcg), the protection
 * of registers against user programs' commands (a6xx_set_cp_protect), the counters' selects,
 * interrupts (nothing here takes them) and UBWC's layout (a6xx_set_ubwc_config: "the GPU kept on"
 * below writes it before the first client). This GPU is of the a740 family and not an A750
 * (adreno_gpu.h: adreno_is_a750 is chip_ids[0] == 0x43051401): what the two have different is the one
 * "eco" register below. Register words: a6xx.xml (A6XX-A7XX), each with its line; values: a6xx_gpu.c.
 */
#define RBBM_GBIF_CLIENT_QOS_CNTL GPU_WORD(0x0011)       /* a6xx.xml:782 RBBM_GBIF_CLIENT_QOS_CNTL */
#define RBBM_GBIF_HALT          GPU_WORD(0x0016) /* :784 RBBM_GBIF_HALT */
#define RBBM_GBIF_HALT_ACK      GPU_WORD(0x0017) /* :786 RBBM_GBIF_HALT_ACK */
#define RBBM_INTERFACE_HANG_INT_CNTL GPU_WORD(0x001f) /* :797 RBBM_INTERFACE_HANG_INT_CNTL */
#define RBBM_PERFCTR_CNTL       GPU_WORD(0x0500) /* :711 RBBM_PERFCTR_CNTL */
#define RBBM_PERFCTR_GPU_BUSY_MASKED GPU_WORD(0x050b) /* :720 RBBM_PERFCTR_GPU_BUSY_MASKED */
#define CP_RB_CNTL              GPU_WORD(0x0802) /* :148 CP_RB_CNTL */
#define CP_RB_RPTR_ADDR         GPU_WORD(0x0804) /* :150 CP_RB_RPTR_ADDR */
#define CP_RB_RPTR              GPU_WORD(0x0806) /* :151 CP_RB_RPTR */
#define CP_RB_WPTR              GPU_WORD(0x0807) /* :152 CP_RB_WPTR */
#define CP_SQE_CNTL             GPU_WORD(0x0808) /* :162 CP_SQE_CNTL (A6XX-A7XX); the A8XX's is 0x0815 */
#define CP_HW_FAULT             GPU_WORD(0x0821) /* :174 CP_HW_FAULT */
#define CP_INTERRUPT_STATUS     GPU_WORD(0x0823) /* :175 CP_INTERRUPT_STATUS */
#define CP_PROTECT_STATUS       GPU_WORD(0x0824) /* :184 CP_PROTECT_STATUS */
#define CP_APRIV_CNTL           GPU_WORD(0x0844) /* :232 CP_APRIV_CNTL */
#define CP_AHB_CNTL             GPU_WORD(0x098d) /* :456 CP_AHB_CNTL (A6XX-A7XX); the A8XX's is 0x0838 */
#define CP_BV_RB_RPTR_ADDR      GPU_WORD(0x0a98) /* :510 CP_BV_RB_RPTR_ADDR (A7XX) */
#define CP_BV_APRIV_CNTL        GPU_WORD(0x0ad0) /* :514 CP_BV_APRIV_CNTL (A7XX) */
#define CP_LPAC_APRIV_CNTL      GPU_WORD(0x0b31) /* :525 CP_LPAC_APRIV_CNTL (A7XX) */
#define UCHE_WRITE_THRU_BASE    GPU_WORD(0x0e07) /* :1205 UCHE_WRITE_THRU_BASE */
#define UCHE_TRAP_BASE          GPU_WORD(0x0e09) /* :1207 UCHE_TRAP_BASE */
#define UCHE_GMEM_RANGE_MIN     GPU_WORD(0x0e0b) /* :1209 UCHE_GMEM_RANGE_MIN */
#define UCHE_GMEM_RANGE_MAX     GPU_WORD(0x0e0d) /* :1210 UCHE_GMEM_RANGE_MAX */
#define UCHE_CACHE_WAYS         GPU_WORD(0x0e17) /* :1211 UCHE_CACHE_WAYS */
#define UCHE_CLIENT_PF          GPU_WORD(0x0e19) /* :1214 UCHE_CLIENT_PF */
#define UCHE_GBIF_GX_CONFIG     GPU_WORD(0x0e3a) /* :1219 UCHE_GBIF_GX_CONFIG */
#define UCHE_CMDQ_CONFIG        GPU_WORD(0x0e3c) /* :1221 UCHE_CMDQ_CONFIG */
#define RB_CMP_DBG_ECO_CNTL     GPU_WORD(0x8e28) /* :2905 RB_CMP_DBG_ECO_CNTL (A6XX-A7XX); the A8XX's is 0x8f02 */
#define RBBM_SECVID_TSB_TRUSTED_BASE GPU_WORD(0xf800) /* :776 RBBM_SECVID_TSB_TRUSTED_BASE */
#define RBBM_SECVID_TSB_TRUSTED_SIZE GPU_WORD(0xf802) /* :777 RBBM_SECVID_TSB_TRUSTED_SIZE */
#define RBBM_SECVID_TSB_CNTL    GPU_WORD(0xf803) /* :778 RBBM_SECVID_TSB_CNTL */
#define UCHE_TRAP_ADDRESS       0x0001fffffffff000ull   /* a6xx_gpu.c a6xx_gpu_init: "adreno_gpu->uche_trap_base = 0x1fffffffff000ull" */
#define GMEM_START              0x1000000u      /* a6xx_gpu.c hw_init: "gmem_range_min = (adreno_is_a740_family(adreno_gpu) || adreno_is_a722(adreno_gpu)) ? SZ_16M : SZ_1M" */
#define GMEM_SIZE               0x180000u       /* a7xx_catalog.c:462 ".gmem = SZ_1M + SZ_512K" of the entry for 0x43030b00 */
#define UCHE_CACHE_WAYS_VALUE   (1u << 23)      /* a6xx_gpu.c hw_init: "if (adreno_is_a7xx(adreno_gpu)) gpu_write(gpu, REG_A6XX_UCHE_CACHE_WAYS, BIT(23))" */
#define HANG_INT_CNTL_VALUE     (1u << 30 | 0xcfffff)   /* ... "adreno_is_a740_family(adreno_gpu)) gpu_write(gpu, REG_A6XX_RBBM_INTERFACE_HANG_INT_CNTL, (1 << 30) | 0xcfffff)" */
#define UCHE_CMDQ_CONFIG_VALUE  (6u << 16 | 6u << 12 | 9u << 8 | 1u << 3 | 1u << 2 | 2u)     /* ... "FIELD_PREP(GENMASK(19, 16), 6) | FIELD_PREP(GENMASK(15, 12), 6) | FIELD_PREP(GENMASK(11, 8), 9) | BIT(3) | BIT(2) | FIELD_PREP(GENMASK(1, 0), 2)" */
#define APRIV_ICACHE            (1u << 0)       /* a6xx_gpu.h: "#define A7XX_APRIV_MASK (A6XX_CP_APRIV_CNTL_ICACHE | A6XX_CP_APRIV_CNTL_RBFETCH | A6XX_CP_APRIV_CNTL_RBPRIVLEVEL | A6XX_CP_APRIV_CNTL_RBRPWB)" */
#define APRIV_RBFETCH           (1u << 1)
#define APRIV_RBPRIVLEVEL       (1u << 2)
#define APRIV_RBRPWB            (1u << 3)
#define APRIV_CDREAD            (1u << 5)       /* "#define A7XX_BR_APRIVMASK (A7XX_APRIV_MASK | A6XX_CP_APRIV_CNTL_CDREAD | A6XX_CP_APRIV_CNTL_CDWRITE)" */
#define APRIV_CDWRITE           (1u << 6)
#define APRIV_A7XX              (APRIV_ICACHE | APRIV_RBFETCH | APRIV_RBPRIVLEVEL | APRIV_RBRPWB)
#define CP_RB_CNTL_VALUE        (12u | 2u << 8) /* msm_gpu.h: MSM_GPU_RB_CNTL_DEFAULT = BUFSZ(ilog2(MSM_GPU_RINGBUFFER_SZ / 8)) | BLKSZ(ilog2(MSM_GPU_RINGBUFFER_BLKSIZE / 8)): 12 | 2 << 8 */
#define RBBM_STATUS_AHB_BUSY    (1u << 0)       /* of rbbm_status: our own register reads, not the core at work */

/* commands (Linux's adreno_pm4.xml); a packet is a header word and so many more */
#define CP_THREAD_CONTROL       0x17
#define CP_MEM_WRITE            0x3d
#define CP_ME_INIT              0x48
#define CP_SET_SECURE_MODE      0x66

static uint32_t
odd_parity(uint32_t v)
{
	return 0x9669 >> (0xf & (v ^ v >> 4 ^ v >> 8 ^ v >> 12 ^ v >> 16 ^ v >> 20 ^ v >> 24 ^ v >> 28)) & 1;
}

static void
ring(uint32_t word)
{
	((uint32_t *)core_ring.memory)[ring_at] = word;
	ring_at = (ring_at + 1) % RING_WORDS;
}

/* The header of a command with so many words after it (a "type 7" packet). */
static void
ring_command(uint32_t command, uint32_t words)
{
	ring(7u << 28 | words | odd_parity(words) << 15 | command << 16 | odd_parity(command) << 23);
}

/* What has been written to the ring since the last time: out to memory, and the core told how far to read. */
static void
ring_send(void)
{
	if (ring_at >= ring_sent) {
		to_memory(core_ring.memory + 4 * ring_sent, 4 * (ring_at - ring_sent));
	} else {
		to_memory(core_ring.memory + 4 * ring_sent, 4 * (RING_WORDS - ring_sent));
		to_memory(core_ring.memory, 4 * ring_at);
	}
	ring_sent = ring_at;
	wr(gpu.base + CP_RB_WPTR, ring_at);
}

/* How far the core says it has read the ring: in the scratch page, as Linux reads it on the A7xx. */
static uint32_t
ring_taken(void)
{
	to_memory(core_scratch.memory + SCRATCH_RPTR, 4);
	return *(volatile uint32_t *)(core_scratch.memory + SCRATCH_RPTR);
}

/* A register read under the bus-hang watch of board/adreno.c (one that does not come back in 300 ms is said in the log
 * from another core, "THE BUS HUNG"). Run 163 (step 22, the first drawing): the thread never said another word after the
 * ring was sent -- it hung on a read of the core's that nothing watched. From here nothing of the core's is read without
 * the watch. */
static uint32_t
rd_watched(struct block *b, const char *name, uint32_t offset)
{
	uint32_t value;

	need(b);
	hakios_mmio_watch(name, b->phys + offset);
	value = rd(b->base + offset);
	hakios_mmio_watch(NULL, 0);
	return value;
}

/*
 * Let the 3D core have what is in the ring, and wait until it has taken all of it and rests. First only the page of ours
 * is looked at -- how far the core says it has read -- and no register of the core's: not while it may be busy. Then,
 * a moment later, the GMU's word of the core's power (the CX half's register, which answers whatever the core does), and
 * then the core's own, each under the watch.
 */
static bool
ring_run(const char *what)
{
	uint32_t taken = ~0u, power, rptr = ~0u, status = ~0u;

	printf("adreno7: %u: about to have the 3D core %s: the ring up to word %u\n", step, what, ring_at);
	hold();
	ring_send();
	for (int i = 0; i < 20000 && taken != ring_at; i++) {
		sleep_us(100);
		taken = ring_taken();
	}
	printf("adreno7: %u: the ring read up to %u of %u, as the page of ours says%s\n", step, taken, ring_at,
	    taken == ring_at ? "" : ": NOT all of it in 2 s");
	sleep_ms(100);                      /* the drawing itself may outlast the reading of its commands */
	power = rd_watched(&gmu, "sptprac_pwr_clk_status", GMU_SPTPRAC_PWR_CLK_STATUS);
	printf("adreno7: %u: the GMU says of the core's power and clock: %#x\n", step, power);
	rptr = rd_watched(&gpu, "cp_rb_rptr", CP_RB_RPTR);
	for (int i = 0; i < 100 && (rptr != ring_at || (status & ~RBBM_STATUS_AHB_BUSY)); i++) {
		sleep_ms(10);
		rptr = rd_watched(&gpu, "cp_rb_rptr", CP_RB_RPTR);
		status = rd_watched(&gpu, "rbbm_status", RBBM_STATUS);
	}
	if (rptr == ring_at && taken == ring_at && !(status & ~RBBM_STATUS_AHB_BUSY) &&
	    rd_watched(&gpu, "cp_hw_fault", CP_HW_FAULT) == 0 && !space_faulted(&core_space)) {
		printf("adreno7: %u: the 3D core has done it (ring read up to %u, by its register %u; status %#x)\n", step, taken, rptr,
		    status);
		return true;
	}
	printf("adreno7: %u: the 3D core does not get through: ring read up to %u (by its register %u) of %u, status %#x, "
	    "interrupts %#x, command processor: fault %#x, interrupts %#x, protection %#x\n", step, taken, rptr, ring_at, status,
	    rd_watched(&gpu, "rbbm_int_0_status", RBBM_INT_0_STATUS), rd_watched(&gpu, "cp_hw_fault", CP_HW_FAULT),
	    rd_watched(&gpu, "cp_interrupt_status", CP_INTERRUPT_STATUS), rd_watched(&gpu, "cp_protect_status", CP_PROTECT_STATUS));
	space_faulted(&core_space);
	return false;
}

static bool
step_core_start(void)
{
	uint32_t eco;

	if (!gmu_ready() || !core_is_on || !core_space_is_on) {
		return false;
	}
	announce("3D core: write its registers as Linux's hw_init does for an a7xx that is not an A750, before it starts the "
	    "command processor: the first writes to the core itself");
	safe(&gpu, "the core has power since step 17 and answered there; its SMMU context is on since step 18");
	put(&gbif, "halt", GBIF_HALT, 0);                                              /* "Clear GBIF halt in case GX domain was not collapsed" */
	put(&gpu, "rbbm_gbif_halt", RBBM_GBIF_HALT, 0);
	put(&gpu, "rbbm_secvid_tsb_cntl", RBBM_SECVID_TSB_CNTL, 0);
	put64(&gpu, "rbbm_secvid_tsb_trusted_base", RBBM_SECVID_TSB_TRUSTED_BASE, 0);  /* "Disable the trusted memory range" */
	put(&gpu, "rbbm_secvid_tsb_trusted_size", RBBM_SECVID_TSB_TRUSTED_SIZE, 0);
	put(&gpu, "rbbm_gbif_client_qos_cntl", RBBM_GBIF_CLIENT_QOS_CNTL, 0x2120212);   /* "else if (adreno_is_a7xx(adreno_gpu)) ... 0x2120212" */
	put(&gpu, "uche_gbif_gx_config", UCHE_GBIF_GX_CONFIG, 0x10240e0);              /* "if (adreno_is_a7xx(adreno_gpu)) ... 0x10240e0" */
	put(&gpu, "rbbm_perfctr_gpu_busy_masked", RBBM_PERFCTR_GPU_BUSY_MASKED, 0xffffffff);    /* "Make all blocks contribute to the GPU BUSY perf counter" */
	put64(&gpu, "uche_trap_base", UCHE_TRAP_BASE, UCHE_TRAP_ADDRESS);              /* "Disable L2 bypass in the UCHE" */
	put64(&gpu, "uche_write_thru_base", UCHE_WRITE_THRU_BASE, UCHE_TRAP_ADDRESS);
	put64(&gpu, "uche_gmem_range_min", UCHE_GMEM_RANGE_MIN, GMEM_START);
	put64(&gpu, "uche_gmem_range_max", UCHE_GMEM_RANGE_MAX, GMEM_START + GMEM_SIZE - 1);       /* "gmem_range_min + adreno_gpu->info->gmem - 1" */
	put(&gpu, "uche_cache_ways", UCHE_CACHE_WAYS, UCHE_CACHE_WAYS_VALUE);
	put(&gpu, "cp_ahb_cntl", CP_AHB_CNTL, 1);                                      /* "Set the AHB default slave response to "ERROR"" */
	put(&gpu, "rbbm_perfctr_cntl", RBBM_PERFCTR_CNTL, 1);                          /* "Turn on performance counters" */
	put(&gpu, "rbbm_interface_hang_int_cntl", RBBM_INTERFACE_HANG_INT_CNTL, HANG_INT_CNTL_VALUE);       /* "Enable fault detection" */
	put(&gpu, "uche_client_pf", UCHE_CLIENT_PF, 1u << 7 | 1);                      /* "gpu_write(gpu, REG_A6XX_UCHE_CLIENT_PF, BIT(7) | 0x1)" */
	put(&gpu, "uche_cmdq_config", UCHE_CMDQ_CONFIG, UCHE_CMDQ_CONFIG_VALUE);
	put(&gpu, "cp_apriv_cntl", CP_APRIV_CNTL, APRIV_A7XX | APRIV_CDREAD | APRIV_CDWRITE);       /* "Enable expanded apriv": A7XX_BR_APRIVMASK */
	put(&gpu, "cp_bv_apriv_cntl", CP_BV_APRIV_CNTL, APRIV_A7XX);                   /* A7XX_APRIV_MASK */
	put(&gpu, "cp_lpac_apriv_cntl", CP_LPAC_APRIV_CNTL, APRIV_A7XX);
	eco = get(&gpu, "rb_cmp_dbg_eco_cntl", RB_CMP_DBG_ECO_CNTL);
	put(&gpu, "rb_cmp_dbg_eco_cntl", RB_CMP_DBG_ECO_CNTL, eco | 1u << 11);         /* a6xx_gpu.c, "else if (adreno_is_a7xx(adreno_gpu))" -- "Disable non-ubwc read reqs from passing write reqs": gpu_rmw(gpu, REG_A6XX_RB_CMP_DBG_ECO_CNTL, BIT(11), BIT(11)); the A750's bit 19 and TPL1_DBG_ECO_CNTL1 are not this GPU's */
	put64(&gpu, "cp_sqe_instr_base", CP_SQE_INSTR_BASE, CORE_SQE_ADDRESS);
	put64(&gpu, "cp_rb_base", CP_RB_BASE, CORE_RING_ADDRESS);
	put(&gpu, "cp_rb_cntl", CP_RB_CNTL, CP_RB_CNTL_VALUE);
	put(&gpu, "cp_rb_wptr", CP_RB_WPTR, 0);
	put64(&gpu, "cp_rb_rptr_addr", CP_RB_RPTR_ADDR, CORE_SCRATCH_ADDRESS + SCRATCH_RPTR);
	put64(&gpu, "cp_bv_rb_rptr_addr", CP_BV_RB_RPTR_ADDR, CORE_SCRATCH_ADDRESS + SCRATCH_BV_RPTR);
	ring_at = ring_sent = 0;
	get(&gpu, "cp_sqe_instr_base", CP_SQE_INSTR_BASE);
	get(&gpu, "cp_rb_base", CP_RB_BASE);
	get(&gpu, "cp_rb_cntl", CP_RB_CNTL);
	get(&gpu, "cp_apriv_cntl", CP_APRIV_CNTL);
	get(&gpu, "rbbm_status", RBBM_STATUS);

	announce("3D core: start its command processor (hw_init: \"Enable the SQE_to start the CP engine\": CP_SQE_CNTL = 1)");
	core_runs = true;
	put(&gpu, "cp_sqe_cntl", CP_SQE_CNTL, 1);
	sleep_ms(20);
	printf("adreno7: %u: alive after it; status %#x, interrupts %#x, command processor: fault %#x, interrupts %#x, "
	    "protection %#x, ring read up to %u\n", step, rd(gpu.base + RBBM_STATUS), rd(gpu.base + RBBM_INT_0_STATUS),
	    rd(gpu.base + CP_HW_FAULT), rd(gpu.base + CP_INTERRUPT_STATUS), rd(gpu.base + CP_PROTECT_STATUS),
	    rd(gpu.base + CP_RB_RPTR));
	get(&smmu, "sgfsr", SMMU_SGFSR);
	if (space_faulted(&core_space)) {
		return false;
	}

	/*
	 * a7xx_cp_init (a6xx_gpu.c): CP_THREAD_CONTROL BIT(27), "Disable concurrent binning before sending CP init"; then
	 * CP_ME_INIT with seven words: the mask "BIT(0) | BIT(1) | BIT(3) | BIT(6) | BIT(8)", 0x00000003 ("Enable multiple
	 * hardware contexts"), 0x20000000 ("Enable error detection"), 0x00000002 ("Operation mode mask"), and the power-up
	 * register list's low word, high word and BIT(31) ("BIT(31) set => read the regs from the list"). The last three are
	 * 0 here, as by the reference: the list is what the core restores after a collapse between frames (IFPC), which Linux
	 * enables for this GPU with its feature message (ADRENO_QUIRK_IFPC; a6xx_hfi_enable_ifpc) -- and no feature message is
	 * sent in this ladder (step 16), so the core never collapses while it is kept, and reads no list.
	 */
	announce("3D core: give it its first commands (a7xx_cp_init): \"no concurrent binning\", \"initialize\"");
	ring_command(CP_THREAD_CONTROL, 1);
	ring(1u << 27);
	ring_command(CP_ME_INIT, 7);
	ring(1u << 0 | 1u << 1 | 1u << 3 | 1u << 6 | 1u << 8);
	ring(0x00000003);                       /* several hardware contexts */
	ring(0x20000000);                       /* error detection */
	ring(0x00000002);                       /* operation mode */
	ring(0);                                /* the register list: none (see above) */
	ring(0);
	ring(0);
	if (!ring_run("initialize its command processor")) {
		return false;
	}
	printf("adreno7: %u: THE 3D CORE TAKES COMMANDS\n", step);
	return true;
}

/* ---- step 21: out of secure mode; a word written on command ------------------------------------------------ */

static bool
step_core_commands(void)
{
	volatile uint32_t *word = (volatile uint32_t *)(core_scratch.memory + SCRATCH_WORD);

	if (!gmu_ready() || !core_runs || !zap_is_loaded) {
		return false;
	}
	announce("3D core: command it out of secure mode (it asks the zap shader), then to write a word into a page of ours "
	    "(hw_init: CP_SET_SECURE_MODE 0 after a6xx_zap_shader_init)");
	ring_command(CP_SET_SECURE_MODE, 1);
	ring(0);
	if (!ring_run("leave secure mode")) {
		return false;
	}
	ring_command(CP_MEM_WRITE, 3);
	ring(CORE_SCRATCH_ADDRESS + SCRATCH_WORD);
	ring(0);
	ring(0x600dc0de);
	if (!ring_run("write a word to memory")) {
		return false;
	}
	to_memory(core_scratch.memory + SCRATCH_WORD, 4);
	printf("adreno7: %u: the page reads %#x: %s\n", step, *word, *word == 0x600dc0de ?
	    "THE 3D CORE WRITES OUR MEMORY ON COMMAND" : "not what it was told to write");
	return *word == 0x600dc0de;
}

/* ---- step 22: a frame filled by the GPU, on the panel ------------------------------------------------------ */

/*
 * The simplest thing the 3D core draws: its 2D engine filling a rectangle with one colour (Mesa's
 * fd6_clear_surface / r2d_setup_common for the A7xx; the registers under Linux's a6xx.xml names),
 * three times for three bands, as board/adreno.c's step 22. What differs from the A6xx: the 2D engine's
 * output format is at 0xa9bf (0xacc0 on an A6xx), the texture unit is told it is a 2D blit
 * (TPL1_A2D_BLT_CNTL), the colour cache's place in GMEM has its own register (RB_CCU_CACHE_CNTL)
 * and the events that write a word when they are done are CP_EVENT_WRITE7's.
 * The picture is 32-bit pixels, the panel's size (PE_current_console; 1600x2560 if it says nothing: the tablet's
 * panel, devices/u880/board.dts),
 * in rows of a multiple of 64 bytes, in memory of ours; the framebuffer driver copies it to the panel.
 */
#define RB_CCU_CACHE_CNTL       0x88e5          /* register numbers: these are written by command */
#define RB_CCU_CNTL             0x8e07
#define GRAS_A2D_BLT_CNTL       0x8400
#define GRAS_A2D_DEST_TL        0x8405
#define GRAS_A2D_DEST_BR        0x8406
#define RB_A2D_BLT_CNTL         0x8c00
#define RB_A2D_PIXEL_CNTL       0x8c01
#define RB_A2D_DEST_BUFFER_INFO 0x8c17
#define RB_A2D_DEST_BUFFER_BASE 0x8c18
#define RB_A2D_DEST_BUFFER_PITCH 0x8c1a
#define RB_A2D_CLEAR_COLOR_DW0  0x8c2c
#define SP_A2D_OUTPUT_INFO      0xa9bf
#define TPL1_A2D_BLT_CNTL       0xb2d2
#define TPL1_A2D_TEX_2D         (1u << 29)
#define FORMAT_8888             0x30
#define BLIT_SOLID_8888         (1u << 7 | FORMAT_8888 << 8 | 0xfu << 20 | 0x10u << 24) /* one colour; all channels; 8-bit (board/adreno.c's) */
#define DEST_BGRA_LINEAR        (FORMAT_8888 | 1u << 10)        /* rows of pixels, blue first in memory */
#define CP_WAIT_FOR_IDLE        0x26            /* adreno_pm4.xml:281 CP_WAIT_FOR_IDLE */
#define CP_BLIT                 0x2c            /* :521 CP_BLIT (A5XX-) */
#define CP_EVENT_WRITE          0x46            /* adreno_pm4.xml:314 CP_EVENT_WRITE7 (A7XX-), 0x46 */
#define EVENT_CCU_FLUSH_COLOR   0x1d
#define EVENT_CACHE_CLEAN       0x31
#define EVENT_WRITE_ENABLED     (1u << 27)      /* the event writes a word to an address when it is done */
#define CORE_TARGET_ADDRESS     0x41000000u
#define SCRATCH_FRAME           0x010           /* of the scratch page: what step 22's last event writes */
#define TARGET_MOST             (64u << 20)

extern void MiniIOMobileFramebufferShow(const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t row_bytes);

static struct gpu_block core_target;
static uint32_t target_width, target_height, target_row;

/* A register of the 3D core (by its word number) written by command, in the order of the other commands. */
static void
ring_register(uint32_t number, uint32_t value)
{
	ring(4u << 28 | 1 | odd_parity(1) << 7 | number << 8 | odd_parity(number) << 27);
	ring(value);
}

#define GRAS_A2D_SCISSOR_TL	0x840a
#define GRAS_A2D_SCISSOR_BR	0x840b
#define SP_VS_BASE	0xa81c
#define SP_PS_BASE	0xa983
#define RB_MRT0_PITCH	0x8823
#define RB_MRT0_BASE	0x8825
#define VFD_VERTEX_BUFFER0_BASE	0xa010
#define VFD_VERTEX_BUFFER0_SIZE	0xa012

#define CP_SET_MODE             0x63
#define CP_SET_VISIBILITY_OVERRIDE 0x64
#define CP_SET_MARKER           0x65
#define CP_DRAW_INDX_OFFSET     0x38
#define MARKER_DIRECT_RENDER    1               /* RM6_DIRECT_RENDER: straight into memory, no bins */
#define DRAW_TRIANGLES_AUTO     (4u | 2u << 6)  /* DI_PT_TRILIST, indices 0, 1, 2 made up */
#define EVENT_CCU_INVALIDATE_DEPTH 0x18
#define EVENT_CCU_INVALIDATE_COLOR 0x19
#define EVENT_LRZ_CACHE_INVALIDATE 0x28
#define EVENT_CACHE_INVALIDATE  0x33
#define RB_DBG_ECO_CNTL         0x8e04          /* Mesa's FD735: magic.RB_DBG_ECO_CNTL is 0x1, and turnip's tu_init_hw writes it with the magic registers */
#define SP_FLOAT_CNTL           0xae04          /* tu_init_hw writes 0 */
#define SP_PERFCTR_ENABLE       0xae0f          /* tu_init_hw writes 0x3f */
#define UCHE_UNKNOWN_0E12       0x0e12          /* Mesa's FD735 raw_magic_regs, its last: 0 */
#define RB_A2D_DEST_FLAG_BUFFER_BASE 0x8c20     /* a6xx.xml: reg64, the destination's flags: none (turnip's r2d_dst writes three words of 0) */
#define RB_A2D_DEST_BUFFER_ARRAY_PITCH 0x8c34   /* a6xx.xml (A7XX-): turnip's image reference writes it */
#define BLIT_SCISSOR            (1u << 16)      /* a6xx_a2d_blt_cntl: SCISSOR */
#define BLIT_IFMT               (0x10u << 24)   /* ... IFMT: the bits BLIT_SOLID_8888 has for it */

/*
 * The variants of one row's clear, one after the other in a run, each let out of the 2D engine's colour cache and
 * looked at in memory before the next (runs 164 and 166: without that, the row was 0 every time): the first is what
 * turnip writes around its r2d clear (tu_clear_blit.cc: r2d_setup_common, r2d_dst, r2d_coords, r2d_clear_value,
 * r2d_run; tu_cmd_buffer.cc: tu_init_hw), the others the reference's board driver's output format register and, one
 * piece at a time on top of the one before, what freedreno's blitter and turnip write around a blit.
 */
#define VARIANTS                5
static const char *const variant_name[VARIANTS] = {
	"as turnip writes it: the output's format register without its first bit",
	"the reference's output format register, that bit set",
	"the same, with the colour cache where the reference's static state has it",
	"the same, with the markers of a render pass straight into memory",
	"the same, with the scissor on, the whole picture in it",
};
static const uint8_t variant_colour[VARIANTS][3] = {
	{ 255, 128, 0 }, { 255, 255, 255 }, { 0, 128, 255 }, { 0, 255, 0 }, { 255, 0, 255 },
};

static void ring_event(uint32_t event);                             /* below, with step 23's: CP_EVENT_WRITE of one event */
static void ring_registers(const uint32_t (*list)[2], uint32_t count);   /* below: a table of a register and its value */

/* What a variant writes before the row's own registers. */
static void
ring_variant(unsigned variant)
{
	switch (variant) {
	case 2:
		ring_command(CP_WAIT_FOR_IDLE, 0);
		ring_register(RB_CCU_CACHE_CNTL, 0xc0000000);   /* the reference's static state */
		break;
	case 3:
		ring_command(CP_SET_MARKER, 1);
		ring(MARKER_DIRECT_RENDER);
		ring_command(CP_SET_VISIBILITY_OVERRIDE, 1);
		ring(1);
		ring_command(CP_SET_MODE, 1);
		ring(0);
		break;
	case 4:
		ring_register(GRAS_A2D_SCISSOR_TL, 0);
		ring_register(GRAS_A2D_SCISSOR_BR, (target_width - 1) | (target_height - 1) << 16);
		break;
	default:
		break;
	}
}

/* The blit controls' bits a variant has besides the one colour, the format and the mask: the 8-bit format of the
 * colour's words (R2D_UNORM8, as freedreno's fd6_blitter and turnip have it), and the scissor for the one that has it. */
static uint32_t
variant_cntl(unsigned variant)
{
	return BLIT_IFMT | (variant == 4 ? BLIT_SCISSOR : 0);
}

/*
 * The first bit of the output's format register (SP_A2D_OUTPUT_INFO): NORM in Mesa's a6xx_sp_2d_dst_format,
 * HALF_PRECISION in 26.2.5's a6xx_sp_a2d_output_info. The reference's board driver sets it; turnip and freedreno
 * leave it out (SP_2D_DST_FORMAT: sint, uint, color_format, srgb, mask).
 */
static uint32_t
variant_norm(unsigned variant)
{
	return variant == 0 ? 0 : 1;
}

/*
 * What the 2D engine has drawn is in its colour cache first (freedreno's fd6_resolve_tile: "CP_BLIT writes to the
 * CCU, unlike CP_EVENT_WRITE::BLIT which writes to sysmem"): the colour cache is told to write itself out (CCU_FLUSH_COLOR,
 * as fd6_emit_flushes ends a blit with), then the cache in front of memory is cleaned, writing a word when it is done
 * (Linux's a6xx_get_footer: CACHE_CLEAN with BIT(27)), and the CP waits for all of it.
 */
static void
ring_out_of_caches(void)
{
	ring_event(EVENT_CCU_FLUSH_COLOR);
	ring_command(CP_EVENT_WRITE, 4);
	ring(EVENT_CACHE_CLEAN | EVENT_WRITE_ENABLED);
	ring(CORE_SCRATCH_ADDRESS + SCRATCH_FRAME);
	ring(0);
	ring(0x0d0e0d0e);
	ring_command(CP_WAIT_FOR_IDLE, 0);
}

/*
 * One rectangle of one colour, as turnip's r2d clear writes it: the blit controls (BLT_CNTL, to the rasterizer and to
 * the render backend; a6xx.xml: SOLID_COLOR, COLOR_FORMAT, MASK, IFMT), the format the shader stage outputs (A7xx's
 * register for it), the texture unit told it is a two-dimensional blit (Mesa's SP_PS_UNKNOWN_B2D2 = 0x20000000: the
 * same bits), the destination (its information, its base, its pitch, its array pitch, its flags: none of the last
 * two), the corners, the four words of the colour (RB_2D_SRC_SOLID_C0..C3: a6xx.xml's RB_A2D_CLEAR_COLOR_DW0..3),
 * then CP_WAIT_FOR_IDLE and CP_BLIT with the one operation, 3 (cp_blit_cmd: BLIT_OP_SCALE).
 */
static void
ring_fill_c(uint32_t top, uint32_t bottom, uint32_t red, uint32_t green, uint32_t blue, uint32_t cntl, uint32_t norm)
{
	ring_register(GRAS_A2D_DEST_TL, top << 16);
	ring_register(GRAS_A2D_DEST_BR, (target_width - 1) | (bottom - 1) << 16);
	ring_register(RB_A2D_CLEAR_COLOR_DW0, red);     /* a register for each part of the colour, 0 to 255 */
	ring_register(RB_A2D_CLEAR_COLOR_DW0 + 1, green);
	ring_register(RB_A2D_CLEAR_COLOR_DW0 + 2, blue);
	ring_register(RB_A2D_CLEAR_COLOR_DW0 + 3, 255);
	ring_register(RB_A2D_BLT_CNTL, (BLIT_SOLID_8888 & ~BLIT_IFMT) | cntl);
	ring_register(GRAS_A2D_BLT_CNTL, (BLIT_SOLID_8888 & ~BLIT_IFMT) | cntl);
	ring_register(SP_A2D_OUTPUT_INFO, norm | FORMAT_8888 << 3 | 0xfu << 12);
	ring_register(TPL1_A2D_BLT_CNTL, TPL1_A2D_TEX_2D);
	ring_register(RB_A2D_PIXEL_CNTL, 0);
	ring_register(RB_A2D_DEST_BUFFER_INFO, DEST_BGRA_LINEAR);
	ring_register(RB_A2D_DEST_BUFFER_BASE, CORE_TARGET_ADDRESS);
	ring_register(RB_A2D_DEST_BUFFER_BASE + 1, 0);
	ring_register(RB_A2D_DEST_BUFFER_PITCH, target_row >> 6);
	ring_register(RB_A2D_DEST_BUFFER_ARRAY_PITCH, 0);
	ring_register(RB_A2D_DEST_FLAG_BUFFER_BASE, 0);
	ring_register(RB_A2D_DEST_FLAG_BUFFER_BASE + 1, 0);
	ring_command(CP_WAIT_FOR_IDLE, 0);
	ring_command(CP_BLIT, 1);
	ring(3);                                /* "scale": the 2D engine's one operation */
}

static void
ring_fill(uint32_t top, uint32_t bottom, uint32_t red, uint32_t green, uint32_t blue)
{
	ring_fill_c(top, bottom, red, green, blue, BLIT_IFMT, 1);
}


/* The pixel at (x, y) of the picture, blue green red alpha. */
static const volatile uint8_t *
target_pixel(uint32_t x, uint32_t y)
{
	return (const volatile uint8_t *)(core_target.memory + (vm_offset_t)y * target_row + 4 * x);
}

static bool
target_pixel_is(const char *where, uint32_t x, uint32_t y, uint8_t red, uint8_t green, uint8_t blue)
{
	const volatile uint8_t *pixel = target_pixel(x, y);
	bool same = pixel[0] == blue && pixel[1] == green && pixel[2] == red;

	printf("adreno7: %u: the pixel %s (%u, %u) is %02x %02x %02x %02x (blue green red alpha; told: %02x %02x %02x ff)%s\n", step,
	    where, x, y, pixel[0], pixel[1], pixel[2], pixel[3], blue, green, red, same ? "" : ": NOT WHAT IT WAS TOLD");
	return same;
}

static void ring_mesa_init(void);         /* after draw_init (below): turnip's initial state of this chip */

static bool
step_frame(void)
{
	volatile uint32_t *word = (volatile uint32_t *)(core_scratch.memory + SCRATCH_FRAME);
	uint32_t context = smmu_context(&core_space), third;
	PE_Video video = { 0 };
	bool drawn[VARIANTS] = { false }, right;
	unsigned use = VARIANTS;

	if (!gmu_ready() || !core_runs || !zap_is_loaded) {
		return false;
	}
	if (PE_current_console(&video) == 0 && video.v_width >= 64 && video.v_height >= 64 && video.v_width <= 4096 &&
	    video.v_height <= 4096) {
		target_width = (uint32_t)video.v_width;
		target_height = (uint32_t)video.v_height;
	} else {
		target_width = 1600;                  /* the tablet's panel (devices/u880/board.dts: "1600 x 2560 BOE panel") */
		target_height = 2560;
	}
	target_row = (4 * target_width + 63) & ~63u;
	printf("adreno7: %u: the panel, as the boot loader's framebuffer has it: %lux%lu, %lu bytes a row, %lu bits a pixel; "
	    "the picture: %ux%u, %u bytes a row\n", step, video.v_width, video.v_height, video.v_rowBytes, video.v_depth,
	    target_width, target_height, target_row);
	if (target_row * target_height > TARGET_MOST) {
		return false;
	}

	announce("3D core: make a picture's worth of memory for it and have its 2D engine fill three bands of colour");
	safe(&smmu, "its registers answered since step 8 (the CX half's power and clock, steps 4 and 5)");
	if (!block_new(&core_space, &core_target, CORE_TARGET_ADDRESS, target_row * target_height, PTE_CORE)) {
		return false;
	}
	/* the tables the SMMU has in use have grown: out to memory, and anything it may have kept of them forgotten */
	space_commit(&core_space);
	put(&smmu, "cb tlbiasid", context + SMMU_CB_TLBIASID, core_space.context);
	put(&smmu, "cb tlbsync", context + SMMU_CB_TLBSYNC, 1);
	if (!wait_for(&smmu, context + SMMU_CB_TLBSTATUS, 1, 0, 100)) {
		printf("adreno7: %u: the SMMU does not finish forgetting old translations\n", step);
		return false;
	}
	*word = 0;
	to_memory(core_scratch.memory + SCRATCH_FRAME, 4);

	/*
	 * turnip's tu_init_hw for an A7xx (tu_cmd_buffer.cc), as far as a 2D clear needs it: the caches forgotten, the
	 * magic registers of this chip and three more of turnip's with them, and the picture drawn straight into memory
	 * (no GMEM fast clear).
	 */
	ring_event(EVENT_CCU_INVALIDATE_COLOR);
	ring_event(EVENT_CCU_INVALIDATE_DEPTH);
	ring_event(EVENT_CACHE_INVALIDATE);
	ring_command(CP_WAIT_FOR_IDLE, 0);
	ring_mesa_init();
	ring_command(CP_WAIT_FOR_IDLE, 0);      /* RB_CCU_CNTL takes effect after one */
	ring_register(RB_CCU_CNTL, 0);
	ring_register(RB_CCU_CACHE_CNTL, 0);
	ring_command(CP_WAIT_FOR_IDLE, 0);
	if (!ring_run("take turnip's initial state and the drawing's registers")) {
		return false;
	}

	/* one row per variant, each looked at before the next */
	for (unsigned v = 0; v < VARIANTS; v++) {
		const uint8_t *c = variant_colour[v];
		uint32_t row = 2 + 2 * v;          /* rows 2, 4, 6, 8, 10 */

		*word = 0;
		to_memory(core_scratch.memory + SCRATCH_FRAME, 4);
		ring_variant(v);
		ring_fill_c(row, row + 1, c[0], c[1], c[2], variant_cntl(v), variant_norm(v));
		ring_out_of_caches();
		if (!ring_run("fill one row and let it out of its caches")) {
			return false;
		}
		to_memory(core_scratch.memory + SCRATCH_FRAME, 4);
		to_memory(core_target.memory + (vm_offset_t)row * target_row, target_row);
		drawn[v] = target_pixel_is(variant_name[v], 0, row, c[0], c[1], c[2]);
		printf("adreno7: %u: the word the cache's cleaning writes, after row %u: %#x (told: 0xd0e0d0e)\\n", step, v, *word);
	}
	printf("adreno7: %u: the rows drawn, by variant:", step);
	for (unsigned v = 0; v < VARIANTS; v++) {
		printf(" %u: %s (%s);", v, drawn[v] ? "yes" : "no", variant_name[v]);
		if (drawn[v] && use == VARIANTS) {
			use = v;
		}
	}
	printf("\n");
	if (use == VARIANTS) {
		printf("adreno7: %u: no variant's row is drawn\n", step);
		return false;
	}

	*word = 0;
	to_memory(core_scratch.memory + SCRATCH_FRAME, 4);
	ring_variant(use);
	third = target_height / 3;
	ring_fill_c(0, third, 255, 128, 0, variant_cntl(use), variant_norm(use));      /* orange */
	ring_fill_c(third, 2 * third, 255, 255, 255, variant_cntl(use), variant_norm(use));
	ring_fill_c(2 * third, target_height, 0, 128, 255, variant_cntl(use), variant_norm(use));
	ring_out_of_caches();
	if (!ring_run("fill a picture")) {
		return false;
	}
	to_memory(core_scratch.memory + SCRATCH_FRAME, 4);
	printf("adreno7: %u: the word it writes when its caches are in memory: %#x (told: 0xd0e0d0e)\n", step, *word);
	to_memory(core_target.memory, core_target.size);
	right = target_pixel_is("at the top left", 0, 0, 255, 128, 0);
	right &= target_pixel_is("in the middle", target_width / 2, target_height / 2, 255, 255, 255);
	right &= target_pixel_is("at the bottom right", target_width - 1, target_height - 1, 0, 128, 255);
	if (!right) {
		printf("adreno7: %u: the picture is not what the 3D core was told to draw\n", step);
		return false;
	}
	MiniIOMobileFramebufferShow((const uint8_t *)core_target.memory, target_width, target_height, target_row);
	printf("adreno7: %u: A PICTURE DRAWN BY THE GPU IS ON THE PANEL: orange, white, blue from the top\n", step);
	return true;
}

/* ---- step 23: a triangle drawn by the 3D pipeline, with shaders of ours ------------------------------------ */

/*
 * What turnip (Mesa's Vulkan driver) programs this GPU with to draw: its start of a command buffer (tu_init_hw,
 * tu6_init_static_regs and the chip's "magic" registers of freedreno_devices.py), its start of drawing straight into
 * memory (tu6_sysmem_render_begin), and the state of its shader blits (r3d_setup, r3d_common) with the two shaders
 * below in place of its own: each register as Mesa's a6xx.xml has it for the A7xx, written out by a script (number,
 * value, name).
 *
 * The first 35 entries are Mesa 26.2.5's own for this chip (src/freedreno/common/freedreno_devices.py, the entry
 * "GPUId(chip_id=0x43030B00, name=\"FD735\")": its raw_magic_regs, in its order, copied by a script and checked
 * register by register against a6xx.xml); the reference's table, for an A750, differs in seven of them and has
 * three that are the A750's generation only (VPC_ATTR_BUF_GMEM_SIZE and _BASE, PC_ATTR_BUF_GMEM_SIZE: Mesa's
 * a7xx_gen3 has gmem_vpc_attr_buf, this GPU is a7xx_gen2), which are left out. The 30 after them are the
 * reference's static state, which turnip's tu_init_hw is still to be compared with for this chip (stage 7 of
 * the plan): they are turnip's for an A750.
 *
 * The vertex shader has nothing to do: the vertex fetch puts each vertex's position into r0 and its colour into r1,
 * and those are its outputs, the colour as varyings 0 to 3. Positions are in pixels already (no viewport transform,
 * no clipping, as r3d's). The fragment shader interpolates the four varyings into r1 (bary.f with the barycentrics
 * the hardware puts into r0.x and r0.y) and that is its colour. The instructions as Mesa's ir3 disassembler tests
 * have them, 16 to a shader (the unit of SP_xS_INSTR_SIZE).
 */
static const uint32_t draw_init[][2] = {
	{ 0x0e17, 0x00000000 },	/* UCHE_CACHE_WAYS (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xb600, 0x11100000 },	/* TPL1_DBG_ECO_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xb602, 0x00040724 },	/* TPL1_DBG_ECO_CNTL1 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xae03, 0x10001400 },	/* SP_CHICKEN_BITS (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xae08, 0x00400400 },	/* SP_CHICKEN_BITS_1 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xae09, 0x00430800 },	/* SP_CHICKEN_BITS_2 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xae0a, 0x00000000 },	/* SP_CHICKEN_BITS_3 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x0e10, 0x00000000 },	/* UCHE_UNKNOWN_0E10 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x0e11, 0x00000000 },	/* UCHE_UNKNOWN_0E11 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xae6c, 0x00000000 },	/* SP_HLSQ_DBG_ECO_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xae00, 0x10000000 },	/* SP_DBG_ECO_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x9804, 0x00001f1f },	/* PC_MODE_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x9e00, 0x00100000 },	/* PC_DBG_ECO_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x9e24, 0x01585600 },	/* PC_UNKNOWN_9E24 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xa600, 0x00008000 },	/* VFD_DBG_ECO_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xae06, 0x00000000 },	/* SP_ISDB_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xae6a, 0x00000000 },	/* SP_UNKNOWN_AE6A (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xae6b, 0x00000080 },	/* SP_HLSQ_TIMEOUT_THRESHOLD_DP (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xae73, 0x00000000 },	/* SP_HLSQ_DBG_ECO_CNTL_1 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xab02, 0x00000000 },	/* SP_HLSQ_MODE_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xab01, 0x00000000 },	/* SP_UNKNOWN_AB01 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xab22, 0x00000000 },	/* SP_UNKNOWN_AB22 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0xb310, 0x00000000 },	/* SP_UNKNOWN_B310 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x0ce2, 0x00000000 },	/* SP_UNKNOWN_0CE2 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x0ce3, 0x00000000 },	/* SP_UNKNOWN_0CE2+1 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x0ce4, 0x00000000 },	/* SP_UNKNOWN_0CE4 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x0ce5, 0x00000000 },	/* SP_UNKNOWN_0CE4+1 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x0ce6, 0x00000000 },	/* SP_UNKNOWN_0CE6 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x0ce7, 0x00000000 },	/* SP_UNKNOWN_0CE6+1 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x80a7, 0x00000000 },	/* GRAS_ROTATION_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x8600, 0x00004800 },	/* GRAS_DBG_ECO_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x8e79, 0x00000000 },	/* RB_UNKNOWN_8E79 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x8899, 0x00000000 },	/* RB_LRZ_CNTL2 (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x8e06, 0x02080000 },	/* RB_CCU_DBG_ECO_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x9600, 0x02000000 },	/* VPC_DBG_ECO_CNTL (Mesa's FD735: freedreno_devices.py, its raw_magic_regs) */
	{ 0x8e07, 0x00000068 },	/* RB_CCU_CNTL (the reference's static state) */
	{ 0x8e01, 0x00000000 },	/* RB_RBP_CNTL (the reference's static state) */
	{ 0x960a, 0x00000001 },	/* VPC_FLATSHADE_MODE_CNTL (the reference's static state) */
	{ 0xaa02, 0x00000000 },	/* SP_PS_OUTPUT_CONST_CNTL (the reference's static state) */
	{ 0xaa03, 0x00000000 },	/* SP_PS_OUTPUT_CONST_MASK (the reference's static state) */
	{ 0xae04, 0x00000000 },	/* SP_NC_MODE_CNTL_2 (the reference's static state) */
	{ 0xae0f, 0x0000003f },	/* SP_PERFCTR_SHADER_MASK (the reference's static state) */
	{ 0xab20, 0x00000000 },	/* SP_GFX_USIZE (the reference's static state) */
	{ 0xb182, 0x00000000 },	/* TPL1_PS_ROTATION_CNTL (the reference's static state) */
	{ 0xa9a8, 0x00000000 },	/* SP_UNKNOWN_A9A8 (the reference's static state) */
	{ 0xab00, 0x00000005 },	/* SP_MODE_CNTL (the reference's static state) */
	{ 0xa009, 0x00000003 },	/* VFD_MODE_CNTL (the reference's static state) */
	{ 0x8811, 0x00000010 },	/* RB_MODE_CNTL (the reference's static state) */
	{ 0x8110, 0x00000002 },	/* GRAS_MODE_CNTL (the reference's static state) */
	{ 0x8818, 0x00000000 },	/* RB_UNKNOWN_8818 (the reference's static state) */
	{ 0x9236, 0x00000000 },	/* VPC_REPLACE_MODE_CNTL (the reference's static state) */
	{ 0x9300, 0x00000000 },	/* VPC_ROTATION_CNTL (the reference's static state) */
	{ 0x9306, 0x00000001 },	/* VPC_SO_OVERRIDE (the reference's static state) */
	{ 0xb183, 0x00000000 },	/* TPL1_PS_SWIZZLE_CNTL (the reference's static state) */
	{ 0x80af, 0x00000000 },	/* GRAS_SC_SCREEN_SCISSOR_CNTL (the reference's static state) */
	{ 0x9602, 0x00000000 },	/* VPC_LB_MODE_CNTL (the reference's static state) */
	{ 0x9e72, 0x00000000 },	/* PC_CONTEXT_SWITCH_GFX_PREEMPTION_MODE (the reference's static state) */
	{ 0xb309, 0x000000a2 },	/* TPL1_MODE_CNTL (the reference's static state) */
	{ 0xa9cb, 0x000000fc },	/* SP_REG_PROG_ID_3 (the reference's static state) */
	{ 0xa007, 0x00000000 },	/* VFD_RENDER_MODE (the reference's static state) */
	{ 0x8864, 0x00000000 },	/* RB_ALPHA_TEST_CNTL (the reference's static state) */
	{ 0x8e09, 0x00000007 },	/* RB_UNKNOWN_8E09 (the reference's static state) */
	{ 0x930a, 0x00000000 },	/* VPC_UNKNOWN_CNTL (the reference's static state) */
	{ 0x8c34, 0x00000000 },	/* RB_A2D_DEST_BUFFER_ARRAY_PITCH (the reference's static state) */
	{ 0x88e5, 0xc0000000 },	/* RB_CCU_CACHE_CNTL (the reference's static state) */
};
/* turnip's tu_init_hw for this chip: Mesa 26.2.5's magic registers of FD735 (draw_init's first 36), the one of
 * them draw_init has not (UCHE_UNKNOWN_0E12), and the three registers turnip writes with them. */
static void
ring_mesa_init(void)
{
	ring_registers(draw_init, 36);
	ring_register(UCHE_UNKNOWN_0E12, 0);
	ring_register(RB_DBG_ECO_CNTL, 1);     /* magic.RB_DBG_ECO_CNTL of FD735 */
	ring_register(SP_FLOAT_CNTL, 0);
	ring_register(SP_PERFCTR_ENABLE, 0x3f);
}

static const uint32_t draw_pass[][2] = {
	{ 0xb307, 0x00000000 },	/* TPL1_WINDOW_OFFSET */
	{ 0x8890, 0x00000000 },	/* RB_WINDOW_OFFSET */
	{ 0x88d4, 0x00000000 },	/* RB_RESOLVE_WINDOW_OFFSET */
	{ 0xab21, 0x00000000 },	/* SP_WINDOW_OFFSET */
	{ 0xb2d1, 0x00000000 },	/* TPL1_A2D_WINDOW_OFFSET */
	{ 0x80a1, 0x03000000 },	/* GRAS_SC_BIN_CNTL */
	{ 0x8800, 0x03000000 },	/* RB_CNTL */
	{ 0x88d3, 0x00000000 },	/* RB_RESOLVE_CNTL_3 */
	{ 0x8812, 0x000003ff },	/* RB_BUFFER_CNTL */
	{ 0x88e4, 0x00000000 },	/* RB_CLEAR_TARGET */
};
static const uint32_t draw_program[][2] = {
	{ 0xab1f, 0x01fffe9f },	/* SP_UPDATE_CNTL */
	{ 0xa827, 0x00000102 },	/* SP_VS_CONST_CONFIG */
	{ 0xa83f, 0x00000000 },	/* SP_HS_CONST_CONFIG */
	{ 0xa867, 0x00000000 },	/* SP_DS_CONST_CONFIG */
	{ 0xa898, 0x00000000 },	/* SP_GS_CONST_CONFIG */
	{ 0xab03, 0x00000102 },	/* SP_PS_CONST_CONFIG */
	{ 0xa823, 0x00000100 },	/* SP_VS_CONFIG */
	{ 0xa83b, 0x00000000 },	/* SP_HS_CONFIG */
	{ 0xa863, 0x00000000 },	/* SP_DS_CONFIG */
	{ 0xa894, 0x00000000 },	/* SP_GS_CONFIG */
	{ 0xab04, 0x00000100 },	/* SP_PS_CONFIG */
	{ 0xa800, 0x00100100 },	/* SP_VS_CNTL_0 (r0 and r1) */
	{ 0xa824, 0x00000001 },	/* SP_VS_INSTR_SIZE (16 instructions) */
	{ 0xa81b, 0x00000000 },	/* SP_VS_PROGRAM_COUNTER_OFFSET */
	{ 0xa81e, 0x00000000 },	/* SP_VS_PVT_MEM_PARAM */
	{ 0xa81f, 0x00000000 },	/* SP_VS_PVT_MEM_BASE */
	{ 0xa820, 0x00000000 },	/* SP_VS_PVT_MEM_BASE+1 */
	{ 0xa821, 0x00000000 },	/* SP_VS_PVT_MEM_SIZE */
	{ 0xa825, 0x00000000 },	/* SP_VS_PVT_MEM_STACK_OFFSET */
	{ 0xa82d, 0x00000000 },	/* SP_VS_VGS_CNTL */
	{ 0xa980, 0x81400100 },	/* SP_PS_CNTL_0 */
	{ 0xab05, 0x00000001 },	/* SP_PS_INSTR_SIZE */
	{ 0xa982, 0x00000000 },	/* SP_PS_PROGRAM_COUNTER_OFFSET */
	{ 0xa985, 0x00000000 },	/* SP_PS_PVT_MEM_PARAM */
	{ 0xa986, 0x00000000 },	/* SP_PS_PVT_MEM_BASE */
	{ 0xa987, 0x00000000 },	/* SP_PS_PVT_MEM_BASE+1 */
	{ 0xa988, 0x00000000 },	/* SP_PS_PVT_MEM_SIZE */
	{ 0xa9a9, 0x00000000 },	/* SP_PS_PVT_MEM_STACK_OFFSET */
	{ 0xaa01, 0x00000000 },	/* SP_PS_VGS_CNTL */
	{ 0x9b00, 0x00000000 },	/* PC_CNTL */
	{ 0x9109, 0x00000000 },	/* VPC_PC_CNTL */
	{ 0x9200, 0x00000000 },	/* VPC_VARYING_INTERP_MODE[0] */
	{ 0x9208, 0x00000000 },	/* VPC_VARYING_REPLACE_MODE[0] */
	{ 0xa803, 0x0f000f04 },	/* SP_VS_OUTPUT[0] */
	{ 0xa813, 0x00000400 },	/* SP_VS_VPC_DEST[0] */
	{ 0x9301, 0x00ff0408 },	/* VPC_VS_CNTL */
	{ 0x9101, 0x00ffff00 },	/* VPC_VS_CLIP_CULL_CNTL */
	{ 0x9311, 0x00ffff00 },	/* VPC_VS_CLIP_CULL_CNTL_V2 */
	{ 0x8001, 0x00000000 },	/* GRAS_CL_VS_CLIP_CULL_DISTANCE */
	{ 0x9b01, 0x00000008 },	/* PC_VS_CNTL */
	{ 0xa802, 0x00000002 },	/* SP_VS_OUTPUT_CNTL */
	{ 0x9104, 0x00ffffff },	/* VPC_VS_SIV_CNTL */
	{ 0x9314, 0x00ffffff },	/* VPC_VS_SIV_CNTL_V2 */
	{ 0x809b, 0x00000000 },	/* GRAS_SU_VS_SIV_CNTL */
	{ 0xa9aa, 0x00000000 },	/* SP_RENDER_CNTL */
	{ 0x9b07, 0x00000006 },	/* PC_STEREO_RENDERING_CNTL */
	{ 0xa008, 0x00000006 },	/* VFD_STEREO_RENDERING_CNTL */
	{ 0x910c, 0x00000006 },	/* VPC_STEREO_RENDERING_CNTL */
	{ 0x910b, 0x00000000 },	/* VPC_STEREO_RENDERING_VIEWMASK */
	{ 0xa000, 0x00000202 },	/* VFD_CNTL_0 */
	{ 0xa0d0, 0x0000000f },	/* VFD_DEST_CNTL[0] */
	{ 0xa0d1, 0x0000004f },	/* VFD_DEST_CNTL[1] */
	{ 0xa001, 0xfcfcfcfc },	/* VFD_CNTL_1 */
	{ 0xa002, 0x0000fcfc },	/* VFD_CNTL_2 */
	{ 0xa003, 0xfcfcfcfc },	/* VFD_CNTL_3 */
	{ 0xa004, 0x000000fc },	/* VFD_CNTL_4 */
	{ 0xa005, 0x0000fcfc },	/* VFD_CNTL_5 */
	{ 0xa006, 0x00000000 },	/* VFD_CNTL_6 */
	{ 0xa090, 0xc8200000 },	/* VFD_FETCH_INSTR[0].INSTR */
	{ 0xa091, 0x00000000 },	/* VFD_FETCH_INSTR[0].STEP_RATE */
	{ 0xa092, 0xc8200200 },	/* VFD_FETCH_INSTR[1].INSTR */
	{ 0xa093, 0x00000000 },	/* VFD_FETCH_INSTR[1].STEP_RATE */
	{ 0xa013, 0x00000020 },	/* VFD_VERTEX_BUFFER[0].STRIDE */
	{ 0xa00e, 0x00000000 },	/* VFD_INDEX_OFFSET */
	{ 0xa00f, 0x00000000 },	/* VFD_INSTANCE_START_OFFSET */
	{ 0x9806, 0x00000000 },	/* PC_PS_CNTL */
	{ 0x8110, 0x00000002 },	/* GRAS_MODE_CNTL */
	{ 0xa99e, 0x01ff7fc0 },	/* SP_PS_INITIAL_TEX_LOAD_CNTL */
	{ 0xa9c7, 0x00000007 },	/* SP_LB_PARAM_LIMIT */
	{ 0xa9c8, 0xfcfcfcfc },	/* SP_REG_PROG_ID_0 */
	{ 0xa9c9, 0xfcfcfc00 },	/* SP_REG_PROG_ID_1 */
	{ 0xa9ca, 0xfcfcfcfc },	/* SP_REG_PROG_ID_2 */
	{ 0xa9cb, 0x0000fcfc },	/* SP_REG_PROG_ID_3 */
	{ 0xa9ae, 0x00000302 },	/* SP_PS_CNTL_1 */
	{ 0xa9c6, 0x00000002 },	/* SP_PS_WAVE_CNTL */
	{ 0x8005, 0x00000001 },	/* GRAS_CL_INTERP_CNTL */
	{ 0x8809, 0x00000401 },	/* RB_INTERP_CNTL */
	{ 0x880a, 0x00000000 },	/* RB_PS_INPUT_CNTL */
	{ 0x8810, 0x00000000 },	/* RB_PS_SAMPLEFREQ_CNTL */
	{ 0x8101, 0x00000000 },	/* GRAS_LRZ_PS_INPUT_CNTL */
	{ 0x8109, 0x00000000 },	/* GRAS_LRZ_PS_SAMPLEFREQ_CNTL */
	{ 0x9212, 0xfffffff0 },	/* VPC_VARYING_LM_TRANSFER_CNTL[0] */
	{ 0x9213, 0xffffffff },	/* VPC_VARYING_LM_TRANSFER_CNTL[1] */
	{ 0x9214, 0xffffffff },	/* VPC_VARYING_LM_TRANSFER_CNTL[2] */
	{ 0x9215, 0xffffffff },	/* VPC_VARYING_LM_TRANSFER_CNTL[3] */
	{ 0x9304, 0xff01ff04 },	/* VPC_PS_CNTL */
	{ 0xa98c, 0xfcfcfc00 },	/* SP_PS_OUTPUT_CNTL */
	{ 0xa98e, 0x00000004 },	/* SP_PS_OUTPUT[0] */
	{ 0xa98b, 0x0000000f },	/* SP_PS_OUTPUT_MASK */
	{ 0xaa02, 0x00000000 },	/* SP_PS_OUTPUT_CONST_CNTL */
	{ 0xaa03, 0x00000000 },	/* SP_PS_OUTPUT_CONST_MASK */
	{ 0x880b, 0x00000000 },	/* RB_PS_OUTPUT_CNTL */
	{ 0x880d, 0x0000000f },	/* RB_PS_OUTPUT_MASK */
	{ 0x8000, 0x00000381 },	/* GRAS_CL_CNTL */
	{ 0x8090, 0x00000000 },	/* GRAS_SU_CNTL */
	{ 0x9108, 0x00000003 },	/* VPC_RAST_CNTL */
	{ 0x9809, 0x00000003 },	/* PC_DGEN_RAST_CNTL */
	{ 0x9307, 0x00000003 },	/* VPC_PS_RAST_CNTL */
	{ 0x9107, 0x00000000 },	/* VPC_RAST_STREAM_CNTL */
	{ 0x9317, 0x00000000 },	/* VPC_RAST_STREAM_CNTL_V2 */
	{ 0x8801, 0x00000000 },	/* RB_RENDER_CNTL */
	{ 0x8116, 0x00000000 },	/* GRAS_SU_RENDER_CNTL */
	{ 0x980a, 0x00000000 },	/* PC_DGEN_SU_CONSERVATIVE_RAS_CNTL */
	{ 0x8099, 0x00000000 },	/* GRAS_SU_CONSERVATIVE_RAS_CNTL */
	{ 0x80d0, 0x00000000 },	/* GRAS_SC_VIEWPORT_SCISSOR[0].TL */
	{ 0x80d1, 0x7fff7fff },	/* GRAS_SC_VIEWPORT_SCISSOR[0].BR */
	{ 0x80b0, 0x00000000 },	/* GRAS_SC_SCREEN_SCISSOR[0].TL */
	{ 0x80b1, 0x7fff7fff },	/* GRAS_SC_SCREEN_SCISSOR[0].BR */
	{ 0x8004, 0x00000000 },	/* GRAS_CL_ARRAY_SIZE */
	{ 0xb300, 0x00000000 },	/* TPL1_RAS_MSAA_CNTL */
	{ 0x80a2, 0x00000000 },	/* GRAS_SC_RAS_MSAA_CNTL */
	{ 0x8802, 0x00000000 },	/* RB_RAS_MSAA_CNTL */
	{ 0xb301, 0x00000004 },	/* TPL1_DEST_MSAA_CNTL */
	{ 0x80a3, 0x00000004 },	/* GRAS_SC_DEST_MSAA_CNTL */
	{ 0x8803, 0x00000004 },	/* RB_DEST_MSAA_CNTL */
	{ 0xa98d, 0x00000001 },	/* SP_PS_MRT_CNTL */
	{ 0x880c, 0x00000001 },	/* RB_PS_MRT_CNTL */
	{ 0xa989, 0x00000000 },	/* SP_BLEND_CNTL */
	{ 0x8865, 0xffff0000 },	/* RB_BLEND_CNTL */
	{ 0x8870, 0x00000000 },	/* RB_DEPTH_PLANE_CNTL */
	{ 0x8871, 0x00000000 },	/* RB_DEPTH_CNTL */
	{ 0x8114, 0x00000000 },	/* GRAS_SU_DEPTH_CNTL */
	{ 0x8094, 0x00000000 },	/* GRAS_SU_DEPTH_PLANE_CNTL */
	{ 0x8880, 0x00000000 },	/* RB_STENCIL_CNTL */
	{ 0x8115, 0x00000000 },	/* GRAS_SU_STENCIL_CNTL */
	{ 0x8888, 0x00000000 },	/* RB_STENCIL_MASK */
	{ 0x8889, 0x00000000 },	/* RB_STENCIL_WRITE_MASK */
	{ 0x8887, 0x00000000 },	/* RB_STENCIL_REF_CNTL */
	{ 0xa996, 0x00000030 },	/* SP_PS_MRT[0] */
	{ 0x8820, 0x00000780 },	/* RB_MRT[0].CONTROL */
	{ 0x8821, 0x00000000 },	/* RB_MRT[0].BLEND_CONTROL */
	{ 0x8822, 0x00002030 },	/* RB_MRT[0].BUF_INFO */
	{ 0x8824, 0x00000000 },	/* RB_MRT[0].ARRAY_PITCH */
	{ 0x8827, 0x00000000 },	/* RB_MRT[0].BASE_GMEM */
	{ 0x880f, 0x00000000 },	/* RB_SRGB_CNTL */
	{ 0xa98a, 0x00000000 },	/* SP_SRGB_CNTL */
	{ 0x8100, 0x00000000 },	/* GRAS_LRZ_CNTL */
	{ 0x8898, 0x00000000 },	/* RB_LRZ_CNTL */
	{ 0x810b, 0x00000000 },	/* GRAS_LRZ_CNTL2 */
	{ 0x8113, 0x00000000 },	/* GRAS_LRZ_DEPTH_BUFFER_INFO */
	{ 0x88f4, 0x00000000 },	/* RB_VRS_CONFIG */
	{ 0xa9ad, 0x00000000 },	/* SP_VRS_CONFIG */
	{ 0x80f4, 0x00000000 },	/* GRAS_VRS_CONFIG */
	{ 0x8102, 0x00000030 },	/* GRAS_LRZ_MRT_BUFFER_INFO_0 */
	{ 0x80a0, 0x00000002 },	/* GRAS_SC_CNTL */
	{ 0x8891, 0x00000001 },	/* RB_SAMPLE_COUNTER_CNTL */
	{ 0x880e, 0x00000000 },	/* RB_DITHER_CNTL */
	{ 0xa9ac, 0x00000000 },	/* SP_DITHER_CNTL */
};
#define GRAS_SC_WINDOW_SCISSOR_TL	0x80f0
#define GRAS_SC_WINDOW_SCISSOR_BR	0x80f1
#define CORE_DRAW_ADDRESS       0x40300000u     /* the shaders and the vertices */
#define DRAW_VS                 0x000
#define DRAW_FS                 0x080
#define DRAW_VERTICES           0x100
#define SCRATCH_DRAW            0x020           /* of the scratch page: what step 23's last event writes */
#define FLOAT_ONE               0x3f800000u

static const uint32_t shader_vs[] = {
	0x00000000, 0x00000000,                 /* nop */
	0x00000000, 0x03000000,                 /* end */
};
static const uint32_t shader_fs[] = {
	0x00002000, 0x47308b04,                 /* (rpt3)bary.f (ei)r1.x, (r)0, r0.x: varyings 0 to 3 into r1 */
	0x00000000, 0x00000500,                 /* (rpt5)nop */
	0x00000000, 0x03000000,                 /* end */
};

static struct gpu_block core_draw;

static void
ring_registers(const uint32_t (*list)[2], uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		ring_register(list[i][0], list[i][1]);
	}
}

static void
ring_event(uint32_t event)
{
	ring_command(CP_EVENT_WRITE, 1);
	ring(event);
}

/* A whole number as a 32-bit float's bits, without the floating point unit the kernel does not use. */
static uint32_t
float_bits(uint32_t n)
{
	uint32_t top = 31;

	if (n == 0) {
		return 0;
	}
	while (!(n >> top)) {
		top--;
	}
	return (127 + top) << 23 | ((top > 23 ? n >> (top - 23) : n << (23 - top)) & 0x7fffff);
}

/* A vertex: its position in pixels (z 0, w 1) and its colour (red, green, blue each 0 or 1, alpha 1). */
static void
draw_vertex(uint32_t *vertex, uint32_t x, uint32_t y, uint32_t rgb)
{
	vertex[0] = float_bits(x);
	vertex[1] = float_bits(y);
	vertex[2] = 0;
	vertex[3] = FLOAT_ONE;
	vertex[4] = rgb & 4 ? FLOAT_ONE : 0;
	vertex[5] = rgb & 2 ? FLOAT_ONE : 0;
	vertex[6] = rgb & 1 ? FLOAT_ONE : 0;
	vertex[7] = FLOAT_ONE;
}

static bool
target_pixel_near(const char *where, uint32_t x, uint32_t y, uint8_t red, uint8_t green, uint8_t blue)
{
	const volatile uint8_t *pixel = target_pixel(x, y);
	bool near = pixel[0] + 12 >= blue && pixel[0] <= blue + 12 && pixel[1] + 12 >= green && pixel[1] <= green + 12 &&
	    pixel[2] + 12 >= red && pixel[2] <= red + 12;

	printf("adreno7: %u: the pixel %s (%u, %u) is %02x %02x %02x %02x (blue green red alpha; about %02x %02x %02x ff "
	    "expected)%s\n", step, where, x, y, pixel[0], pixel[1], pixel[2], pixel[3], blue, green, red,
	    near ? "" : ": NOT WHAT IT SHOULD BE");
	return near;
}

/*
 * What turnip sends around a command buffer on an A7xx and around a pass drawn straight into memory without
 * concurrent binning (tu_cmd_buffer.cc: tu6_init_hw, tu6_emit_renderpass_control, tu_emit_cache_flush_ccu), which
 * the reference's board driver did not: step 23 read against Mesa for this chip on 2026-12-07, its addresses and
 * values were all right, these were not there.
 */
#define THREAD_SYNC             (1u << 31)      /* CP_THREAD_CONTROL: the threads wait for each other first */
#define THREAD_BR               1               /* ... its THREAD: the render thread (cp_thread: CP_SET_THREAD_BR) */
#define THREAD_BOTH             3               /* ... the render and the visibility threads */
#define THREAD_BV               2               /* ... the visibility thread alone (cp_thread: CP_SET_THREAD_BV) */
#define CP_WAIT_TIMESTAMP       0x14            /* adreno_pm4.xml (A7XX-): wait until the number at an address is SRC_0 or more */
#define THREAD_CONCURRENT_BIN_DISABLE (1u << 27) /* ... concurrent binning off */
#define EVENT_CCU_CLEAN_COLOR   0x21            /* adreno_pm4.xml: CCU_CLEAN_COLOR */
#define EVENT_CCU_CLEAN_DEPTH   0x20            /* ... CCU_CLEAN_DEPTH */
#define SP_PS_CNTL_0            0xa980          /* a6xx.xml: the fragment shader's control; 0, that no early preamble runs */
#define SP_UPDATE_CNTL          0xab1f          /* a6xx.xml (A7XX): what each bit has loaded queued is forgotten */
#define CP_SKIP_IB2_ENABLE_GLOBAL 0x1d          /* adreno_pm4.xml */
#define GRAS_BIN_FOVEAT         0x8008          /* a6xx.xml (A7XX): turnip resets the bins' scaling with it */
#define RB_BIN_FOVEAT           0x88f5
#define CP_SET_DRAW_STATE       0x43            /* adreno_pm4.xml */
#define CP_SET_DRAW_STATE_DISABLE_ALL 0x040000  /* CP_SET_DRAW_STATE: DISABLE_ALL_GROUPS (pos 18), no group, count 0 */

static bool
step_triangle(void)
{
	volatile uint32_t *word = (volatile uint32_t *)(core_scratch.memory + SCRATCH_DRAW);
	uint32_t context = smmu_context(&core_space), *vertices;
	uint32_t top_x, top_y, left_x, right_x, bottom_y, middle_x, middle_y;
	bool right;

	if (!gmu_ready() || !core_runs || core_target.memory == 0) {
		return false;
	}
	announce("3D core: make memory for two shaders of ours and three vertices; have the 3D pipeline draw a triangle with them");
	safe(&smmu, "its registers answered since step 8 (the CX half's power and clock, steps 4 and 5)");
	if (!block_new(&core_space, &core_draw, CORE_DRAW_ADDRESS, 4096, PTE_CORE)) {
		return false;
	}
	space_commit(&core_space);
	put(&smmu, "cb tlbiasid", context + SMMU_CB_TLBIASID, core_space.context);
	put(&smmu, "cb tlbsync", context + SMMU_CB_TLBSYNC, 1);
	if (!wait_for(&smmu, context + SMMU_CB_TLBSTATUS, 1, 0, 100)) {
		printf("adreno7: %u: the SMMU does not finish forgetting old translations\n", step);
		return false;
	}
	memcpy((void *)(core_draw.memory + DRAW_VS), shader_vs, sizeof(shader_vs));
	memcpy((void *)(core_draw.memory + DRAW_FS), shader_fs, sizeof(shader_fs));
	top_x = target_width / 2;
	top_y = target_height / 5;
	left_x = target_width / 10;
	right_x = target_width - target_width / 10;
	bottom_y = target_height * 7 / 10;
	vertices = (uint32_t *)(core_draw.memory + DRAW_VERTICES);
	draw_vertex(vertices, top_x, top_y, 4);                 /* red at the top */
	draw_vertex(vertices + 8, left_x, bottom_y, 2);         /* green at the bottom left */
	draw_vertex(vertices + 16, right_x, bottom_y, 1);       /* blue at the bottom right */
	to_memory(core_draw.memory, core_draw.size);
	*word = 0;
	to_memory(core_scratch.memory + SCRATCH_DRAW, 4);

	/* the picture of step 22 painted over dark grey by the 2D engine, out of the colour cache */
	ring_register(RB_CCU_CNTL, 0);
	ring_register(RB_CCU_CACHE_CNTL, 0);
	ring_fill(0, target_height, 32, 32, 32);
	ring_event(EVENT_CCU_FLUSH_COLOR);
	ring_command(CP_WAIT_FOR_IDLE, 0);

	/*
	 * The beginning of a command buffer as turnip has it on an A7xx (tu_cmd_buffer.cc): the threads wait for each
	 * other, the draw states are all off, the colour and the depth caches are cleaned before they are forgotten
	 * (tu_emit_cache_flush_ccu: "invalidating CCU while it still has data in it doesn't work"), the instruction
	 * cache too is forgotten (the shaders are new), then the static state, SP_PS_CNTL_0 at 0 (has_early_preamble:
	 * no early preamble of another command buffer is run) and SP_UPDATE_CNTL.
	 */
	ring_command(CP_THREAD_CONTROL, 1);
	ring(THREAD_SYNC | THREAD_BOTH);
	ring_command(CP_SET_DRAW_STATE, 3);
	ring(CP_SET_DRAW_STATE_DISABLE_ALL);
	ring(0);
	ring(0);
	ring_event(EVENT_CCU_CLEAN_COLOR);
	ring_event(EVENT_CCU_CLEAN_DEPTH);
	ring_event(EVENT_CCU_INVALIDATE_COLOR);
	ring_event(EVENT_CCU_INVALIDATE_DEPTH);
	ring_event(EVENT_LRZ_CACHE_INVALIDATE);
	ring_event(EVENT_CACHE_INVALIDATE);
	ring_command(CP_WAIT_FOR_IDLE, 0);
	ring_registers(draw_init, sizeof(draw_init) / sizeof(draw_init[0]));
	ring_command(CP_WAIT_FOR_IDLE, 0);      /* RB_CCU_CNTL takes effect after one */
	ring_register(SP_PS_CNTL_0, 0);
	ring_register(SP_UPDATE_CNTL, 0x01fffe9f);   /* draw_program's value: every stage's state */
	ring_command(CP_WAIT_FOR_IDLE, 0);

	/*
	 * tu6_sysmem_render_begin: the whole picture, in memory. Without concurrent binning turnip names the render
	 * thread with concurrent binning off (CP_THREAD_CONTROL: THREAD(BR) | CONCURRENT_BIN_DISABLE); the marker of
	 * a render pass straight into memory; the second level's indirect buffer off; the caches cleaned and forgotten
	 * again as the CCU state changes (tu_emit_cache_flush_ccu: TU_CMD_CCU_SYSMEM); the visibility forced on for
	 * everything, the mode; and the bins' scaling reset (has_hw_bin_scaling).
	 */
	ring_command(CP_THREAD_CONTROL, 1);
	ring(THREAD_BR | THREAD_CONCURRENT_BIN_DISABLE);
	ring_registers(draw_pass, sizeof(draw_pass) / sizeof(draw_pass[0]));
	ring_register(GRAS_SC_WINDOW_SCISSOR_TL, 0);
	ring_register(GRAS_SC_WINDOW_SCISSOR_BR, (target_width - 1) | (target_height - 1) << 16);
	ring_register(GRAS_A2D_SCISSOR_TL, 0);
	ring_register(GRAS_A2D_SCISSOR_BR, (target_width - 1) | (target_height - 1) << 16);
	ring_command(CP_SET_MARKER, 1);
	ring(MARKER_DIRECT_RENDER);
	ring_command(CP_SKIP_IB2_ENABLE_GLOBAL, 1);
	ring(0);
	ring_event(EVENT_CCU_CLEAN_COLOR);
	ring_event(EVENT_CCU_CLEAN_DEPTH);
	ring_event(EVENT_CCU_INVALIDATE_COLOR);
	ring_event(EVENT_CCU_INVALIDATE_DEPTH);
	ring_command(CP_SET_VISIBILITY_OVERRIDE, 1);
	ring(1);
	ring_command(CP_SET_MODE, 1);
	ring(0);
	ring_register(GRAS_BIN_FOVEAT, 0);
	ring_register(RB_BIN_FOVEAT, 0);

	/* the program, the vertices, the target */
	ring_registers(draw_program, sizeof(draw_program) / sizeof(draw_program[0]));
	ring_register(SP_VS_BASE, CORE_DRAW_ADDRESS + DRAW_VS);
	ring_register(SP_VS_BASE + 1, 0);
	ring_register(SP_PS_BASE, CORE_DRAW_ADDRESS + DRAW_FS);
	ring_register(SP_PS_BASE + 1, 0);
	ring_register(VFD_VERTEX_BUFFER0_BASE, CORE_DRAW_ADDRESS + DRAW_VERTICES);
	ring_register(VFD_VERTEX_BUFFER0_BASE + 1, 0);
	ring_register(VFD_VERTEX_BUFFER0_SIZE, 3 * 32);
	ring_register(RB_MRT0_PITCH, target_row >> 6);
	ring_register(RB_MRT0_BASE, CORE_TARGET_ADDRESS);
	ring_register(RB_MRT0_BASE + 1, 0);

	ring_command(CP_DRAW_INDX_OFFSET, 3);
	ring(DRAW_TRIANGLES_AUTO);
	ring(1);                                /* one instance */
	ring(3);                                /* three vertices */

	ring_event(EVENT_CCU_FLUSH_COLOR);
	ring_command(CP_EVENT_WRITE, 4);
	ring(EVENT_CACHE_CLEAN | EVENT_WRITE_ENABLED);
	ring(CORE_SCRATCH_ADDRESS + SCRATCH_DRAW);
	ring(0);
	ring(0x0d0e0d0e);
	ring_command(CP_WAIT_FOR_IDLE, 0);
	if (!ring_run("draw a triangle")) {
		return false;
	}
	to_memory(core_scratch.memory + SCRATCH_DRAW, 4);
	printf("adreno7: %u: the word it writes when its caches are in memory: %#x (told: 0xd0e0d0e)\n", step, *word);
	to_memory(core_target.memory, core_target.size);
	middle_x = (top_x + left_x + right_x) / 3;
	middle_y = (top_y + 2 * bottom_y) / 3;
	right = target_pixel_near("in a corner, outside the triangle", 2, 2, 32, 32, 32);
	right &= target_pixel_near("in the middle of the triangle (a third of each colour)", middle_x, middle_y, 85, 85, 85);
	right &= target_pixel_near("just under its top (red)", top_x, top_y + 4, 255, 0, 0);
	target_pixel_near("just inside its bottom left (green)", left_x + 8, bottom_y - 2, 0, 255, 0);
	target_pixel_near("just inside its bottom right (blue)", right_x - 8, bottom_y - 2, 0, 0, 255);
	MiniIOMobileFramebufferShow((const uint8_t *)core_target.memory, target_width, target_height, target_row);
	if (!right) {
		printf("adreno7: %u: the picture is not what the 3D pipeline was told to draw (it is on the panel as it is)\n", step);
		return false;
	}
	printf("adreno7: %u: A TRIANGLE DRAWN BY THE GPU'S 3D PIPELINE AND SHADERS OF OURS IS ON THE PANEL: red at the top, "
	    "green and blue below, the colours blended between\n", step);
	return true;
}

/*
 * The GPU block's bus told to let what is under way finish and to start nothing more, then let
 * go again (Linux's a6xx_bus_clear_pending_transactions, as a6xx_gmu_shutdown has it): a core
 * whose SMMU context is taken away under a request leaves the SMMU waiting for good (seen on the reference's
 * first phone, board/adreno.c).
 */
static void
core_bus_halt(void)
{
	wr(gbif.base + GBIF_HALT, 1);
	for (int i = 0; i < 100000 && !(rd(gbif.base + GBIF_HALT_ACK) & 1); i++) {
	}
	wr(gbif.base + GBIF_HALT, 2);
	for (int i = 0; i < 100000 && !(rd(gbif.base + GBIF_HALT_ACK) & 2); i++) {
	}
	wr(gbif.base + GBIF_HALT, 0);
}

/* The 3D core's power switch, should the GMU have left it on (Linux turns it off itself: a6xx_gmu_force_off). */
static void
gx_off(void)
{
	uint32_t gx = rd(gpucc.base + GPUCC_GX_GDSCR);

	if (gx & GDSC_POWER_ON) {
		wr(gpucc.base + GPUCC_GX_GDSCR, gx | GDSC_SW_COLLAPSE);
		wait_for(&gpucc, GPUCC_GX_GDSCR, GDSC_POWER_ON, 0, 100);
		printf("adreno7: the 3D core's switch was left on: turned off (%#x)\n", rd(gpucc.base + GPUCC_GX_GDSCR));
	}
}

/*
 * The 3D core given back, the GMU held in reset again, the zap shader given up, the GMU's RSC asleep,
 * the streams sent nowhere: before CX goes off (Linux: a6xx_gmu_shutdown).
 */
static void
gmu_stop(void)
{
	if (core_runs) {
		/* (what the core looks like when it is given back: a GMU that then does not answer may have its reasons here) */
		printf("adreno7: the 3D core before it is stopped: status %#x, interrupts %#x, ring read up to %u of %u\n",
		    rd(gpu.base + RBBM_STATUS), rd(gpu.base + RBBM_INT_0_STATUS), rd(gpu.base + CP_RB_RPTR), ring_at);
		core_bus_halt();
		printf("adreno7: the GPU block's bus halted and let go again (gbif halt_ack %#x)\n", rd(gbif.base + GBIF_HALT_ACK));
		core_runs = false;
	}
	if (core_asked) {               /* a6xx_gmu_clear_oob(GPU_SET) */
		wr(gmu.base + GMU_HOST2GMU_INTR_SET, GMU_CORE_RELEASE);
		sleep_ms(1);
		core_asked = core_is_on = false;
	}
	if (gmu_started) {              /* a6xx_gmu_notify_slumber for an A7xx */
		uint32_t slumber[3] = { 0, 0, 0 };

		wr(gmu.base + GMU_POWER_COUNTER_ENABLE, 0);
		printf("adreno7: telling the GMU to drop its votes (\"prepare slumber\")\n");
		hfi_send("\"prepare slumber\"", HFI_PREPARE_SLUMBER, slumber, 3);
		wr(gmu.base + GMU_AO_AHB_FENCE_CTRL, 0);
		gmu_started = false;
	}
	if (gmu_runs) {
		wr(gmu.base + GMU_CM3_SYSRESET, 1);
		gmu_runs = false;
	}
	if (hfi_up) {
		hfi_up = false;
		gx_off();
	}
	if (zap_is_loaded) {            /* the next kernel loads its own: see step_zap_load() */
		printf("adreno7: the zap shader: %s\n", zap_unload() ? "TrustZone has given it up" :
		    "TRUSTZONE DOES NOT GIVE IT UP; the next kernel will find it there");
		zap_is_loaded = false;
	}
	if (rscc_set_up && !(rd(rscc.base + RSCC_RSC_STATUS0_DRV0) & RSCC_ASLEEP)) {   /* a6xx_rpmh_stop */
		wr(gmu.base + GMU_RSCC_CONTROL_REQ, 1);
		wait_for(&rscc, RSCC_RSC_STATUS0_DRV0, RSCC_ASLEEP, RSCC_ASLEEP, 10);
		wr(gmu.base + GMU_RSCC_CONTROL_REQ, 0);
		printf("adreno7: the GMU's RSC: status %#x\n", rd(rscc.base + RSCC_RSC_STATUS0_DRV0));
	}
	if (lpac_stream_is_on) {
		wr(smmu.base + SMMU_SMR(LPAC_MATCH), 0);
		wr(smmu.base + SMMU_S2CR(LPAC_MATCH), SMMU_S2CR_FAULT);
		lpac_stream_is_on = false;
	}
	if (second_space_is_on) {        /* sgpu_stream1=2's empty context */
		space_faulted(&second_space);
		space_off(&second_space, LPAC_MATCH);
		second_space_is_on = false;
	}
	if (core_space_is_on) {
		space_faulted(&core_space);
		space_off(&core_space, CORE_MATCH);
		core_space_is_on = false;
	}
	if (gmu_space_is_on) {
		space_off(&gmu_space, GMU_MATCH);
		gmu_space_is_on = false;
	}
	if (tcm_retained) {             /* Linux leaves it on (a warm start next time); a run here starts cold */
		wr(cx_misc.base + CX_MISC_TCM_RET_CNTL, 0);
		tcm_retained = false;
	}
}

/*
 * Step 4's when it finds CX on: what a kernel before this one started and did not stop, stopped as
 * gmu_stop() would, nothing of it known here -- the bus halted, the GMU held in reset, the zap shader
 * given up, the 3D core's switch off, the GMU's RSC asleep, the SMMU's first three stream entries and
 * contexts sent nowhere, the GMU's memories not kept; then CX off. Registers behind a clock that is off
 * are not touched. True when CX has gone off.
 */
static bool
stale_stop(void)
{
	uint64_t answer;

	need(&gmu);
	need(&rscc);
	need(&gbif);
	need(&gpu);
	if (cbcr_runs(rd(gpucc.base + GPUCC_CX_GMU_CBCR))) {
		get(&gmu, "cm3_sysreset", GMU_CM3_SYSRESET);
		get(&gmu, "cm3_fw_init_result", GMU_CM3_FW_INIT_RESULT);
		if (rd(gpucc.base + GPUCC_GX_GDSCR) & GDSC_POWER_ON) {
			core_bus_halt();
		}
		put(&gmu, "cm3_sysreset", GMU_CM3_SYSRESET, 1);
		answer = ~0ull;
		printf("adreno7: %u: a zap shader of that kernel: %s\n", step, scm("to give up the zap shader", SCM_64 | SCM_SIP |
		    SCM_PAS_SHUTDOWN, PAS_GPU, &answer) == 0 && answer == 0 ? "given up" : "none, or not given up");
		gx_off();
		if (rd(rscc.base + RSCC_SEQ_MEM_0_DRV0_A7) == 0xeaaae5a0 && !(rd(rscc.base + RSCC_RSC_STATUS0_DRV0) & RSCC_ASLEEP)) {
			put(&gmu, "rscc_control_req", GMU_RSCC_CONTROL_REQ, 1);
			wait_for(&rscc, RSCC_RSC_STATUS0_DRV0, RSCC_ASLEEP, RSCC_ASLEEP, 100);
			get(&rscc, "rsc_status0_drv0", RSCC_RSC_STATUS0_DRV0);
			put(&gmu, "rscc_control_req", GMU_RSCC_CONTROL_REQ, 0);
		}
	} else {
		printf("adreno7: %u: the GMU's clock is off: its registers are left alone\n", step);
		gx_off();
	}
	if (cbcr_runs(rd(gpucc.base + GPUCC_HLOS1_VOTE_GPU_SMMU_CBCR)) && smmu_layout()) {
		for (uint32_t i = 0; i < 3; i++) {
			put(&smmu, "smr", SMMU_SMR(i), 0);
			put(&smmu, "s2cr", SMMU_S2CR(i), SMMU_S2CR_FAULT);
		}
		put(&smmu, "cb0 sctlr", smmu_pages * smmu_page + SMMU_CB_SCTLR, 0);
		put(&smmu, "cb1 sctlr", (smmu_pages + 1) * smmu_page + SMMU_CB_SCTLR, 0);
		/* (the second stream's context, sgpu_stream1=2's, only if it is written as this driver writes one: the context
		 * may be the secure world's on this tablet, and is then left alone) */
		if ((rd(smmu.base + smmu_page + SMMU_CBAR(SECOND_CONTEXT)) & 0x30000) == (SMMU_CBAR_STAGE_1 & 0x30000) &&
		    rd(smmu.base + smmu_page + SMMU_CBA2R(SECOND_CONTEXT)) == SMMU_CBA2R_64_BIT &&
		    (rd(smmu.base + (smmu_pages + SECOND_CONTEXT) * smmu_page + SMMU_CB_TTBR0 + 4) >> 16 & 0xff) == SECOND_CONTEXT) {
			put(&smmu, "cb2 sctlr", (smmu_pages + SECOND_CONTEXT) * smmu_page + SMMU_CB_SCTLR, 0);
		}
	}
	put(&cx_misc, "tcm_ret_cntl", CX_MISC_TCM_RET_CNTL, 0);
	put(&gpucc, "cx_gdscr", GPUCC_CX_GDSCR, (rd(gpucc.base + GPUCC_CX_GDSCR) & ~GDSC_RETAIN_FF) | GDSC_SW_COLLAPSE);
	for (int i = 0; i < 1000 && cx_is_on(); i++) {
		sleep_us(100);
	}
	get(&gpucc, "cx_gdscr", GPUCC_CX_GDSCR);
	get(&gpucc, "cx_gds_hw_ctrl", GPUCC_CX_GDS_HW_CTRL);
	if (cx_is_on()) {
		printf("adreno7: %u: CX STAYS ON (someone else's vote?): a restart of the phone gets the GPU back\n", step);
		return false;
	}
	printf("adreno7: %u: what the earlier kernel left is off; going on from nothing\n", step);
	return true;
}

/*
 * What steps 3 to 5 turned on, off again in reverse: the GMU's clocks away as Linux puts them (the branches, then
 * the shared RCGs parked on the crystal, then the PLL), the GPLL0 tap given back, CX off, and last of all the
 * clock of the GPU clock controller's registers if step 3 turned it on -- after the last access to that controller.
 */
static void
undo(void)
{
	static const char *const rcg_names[4] = { "gmu_clk_src", "hub_clk_src" };

	if (!ahb_started && !cx_started && !rails_voted && clocks_started_count == 0 && pll_votes_set == 0 && !pll1_rated &&
	    !pll1_started && rcgs_set_count == 0 && !gmu_space_is_on && !core_space_is_on && !second_space_is_on) {
		return;
	}
	step = 0;
	printf("adreno7: turning off again what the steps turned on\n");
	gmu_stop();
	/* the branches, the last one first: only those this run turned on */
	for (unsigned i = clocks_started_count; i-- > 0;) {
		struct block *b = clocks_started[i].block;
		uint32_t at = clocks_started[i].cbcr;

		printf("adreno7: off again: %s %s at %#x: %#x\n", b->name, clocks_started[i].name, b->phys + at, rd(b->base + at) & ~CBCR_ENABLE);
		wr(b->base + at, rd(b->base + at) & ~CBCR_ENABLE);
	}
	for (unsigned i = 0; i < rcgs_forced_count; i++) {
		wr(gpucc.base + rcgs_forced[i], rd(gpucc.base + rcgs_forced[i]) & ~RCG_ROOT_EN);
	}
	/*
	 * The shared RCGs parked on the crystal before what fed them goes away (clk-rcg2.c clk_rcg2_shared_disable: "If
	 * this RCG is enabled at boot, and the parent is turned off, the RCG will get stuck on").
	 */
	for (unsigned i = rcgs_set_count; i-- > 0;) {
		rcg_park(i < 2 ? rcg_names[i] : "a clock source", rcgs_set[i]);
	}
	if (pll1_rated) {
		if (!pll1_was_on) {
			/* stopped as Linux stops it, and then its words as step 3 found them (the configuration words Linux's probe
			 * writes are left as it leaves them); MODE last: a Lucid OLE latches its words as it leaves reset */
			pll1_disable("PLL 1");
			wr(gpucc.base + GPUCC_PLL1_MODE + PLL_L_VAL, (rd(gpucc.base + GPUCC_PLL1_MODE + PLL_L_VAL) & ~PLL_L_VAL_MASK) |
			    (pll1_was.l & PLL_L_VAL_MASK));
			wr(gpucc.base + GPUCC_PLL1_MODE + PLL_ALPHA_VAL, pll1_was.alpha);
			wr(gpucc.base + GPUCC_PLL1_MODE + PLL_USER_CTL, pll1_was.user_ctl);
			wr(gpucc.base + GPUCC_PLL1_MODE + PLL_OPMODE, pll1_was.opmode);
			wr(gpucc.base + GPUCC_PLL1_MODE, pll1_was.mode);
			printf("adreno7: PLL 1 as step 3 found it, stopped: L %#x, alpha %#x, user ctl %#x, opmode %#x, mode %#x\n",
			    rd(gpucc.base + GPUCC_PLL1_MODE + PLL_L_VAL), rd(gpucc.base + GPUCC_PLL1_MODE + PLL_ALPHA_VAL),
			    rd(gpucc.base + GPUCC_PLL1_MODE + PLL_USER_CTL), rd(gpucc.base + GPUCC_PLL1_MODE + PLL_OPMODE),
			    rd(gpucc.base + GPUCC_PLL1_MODE));
		} else if (pll1_rate(pll1_was.l, pll1_was.alpha, "pll1 mode (the rate as step 3 found it)")) {
			printf("adreno7: PLL 1 runs on, at the rate step 3 found it: L %#x, alpha %#x\n", pll1_was.l, pll1_was.alpha);
		}
	}
	if (pll_votes_set) {
		wr(gcc.base + GCC_PLL_VOTE, rd(gcc.base + GCC_PLL_VOTE) & ~pll_votes_set);
	}
	if (cx_started) {
		wr(gpucc.base + GPUCC_CX_GDSCR, (rd(gpucc.base + GPUCC_CX_GDSCR) & ~GDSC_RETAIN_FF) | GDSC_SW_COLLAPSE);
		sleep_us(100);
	}
	printf("adreno7: done: cx_gdscr %#x, cx_gds_hw_ctrl %#x, cx_gmu %#x, pll votes %#x\n", rd(gpucc.base + GPUCC_CX_GDSCR),
	    rd(gpucc.base + GPUCC_CX_GDS_HW_CTRL), rd(gpucc.base + GPUCC_CX_GMU_CBCR), rd(gcc.base + GCC_PLL_VOTE));
	if (ahb_started) {
		/* the GPU clock controller's register clock, off again as step 3 found it: the last access to that controller is above */
		wr(gcc.base + GCC_GPU_QMIP_AHB_CBCR, rd(gcc.base + GCC_GPU_QMIP_AHB_CBCR) & ~CBCR_ENABLE);
		ahb_started = false;
		printf("adreno7: gcc_qmip_gpu_ahb_clk as step 3 found it, off: %#x\n", rd(gcc.base + GCC_GPU_QMIP_AHB_CBCR));
	}
	if (rails_voted) {
		/* the rails given back when nothing of the GPU's is on any more */
		rails_voted = false;
		(void)rails(0, 0, 0);
	}
}

/* ---- the GPU kept on, for the system to draw with (boot-arg gpu=1) -------------------------------------- */

/*
 * With boot-arg gpu=1 on this tablet the steps up to 21 are made without a pause and nothing is undone:
 * the 3D core stays powered and taking commands, and the service HakiosGPU (iokit/Kernel/BoardGPU.cpp)
 * hands it to programs through the interface of Linux's msm driver, which Mesa's freedreno speaks -- as
 * board/adreno.c does for the A660 family with the same boot-arg. BoardGPU.cpp calls hakios_gpu_...();
 * there, while this GPU is kept, each of those that touches the GPU comes here (adreno7_gpu_...()). The
 * allocator of the 3D core's addresses is board/adreno.c's own (it touches nothing of the GPU's), given
 * the range below (hakios_gpu_addresses()). The caller holds one lock around all of these.
 *
 * What differs from the A6xx: the command that ends a submission and writes its number is CP_EVENT_WRITE7's
 * CACHE_CLEAN with an address (Linux's a7xx_submit), which is what steps 22 and 23 end with; the core's
 * own command streams name the BR thread (CP_THREAD_CONTROL), as Linux's do; and the layout of compressed
 * pictures (UBWC) is set as Linux's a6xx_set_ubwc_config sets it for this SoC's UBWC 4.0, before the first
 * client: Mesa lays the pictures out by the same numbers, which are answered to it as parameters.
 */
#define GPU_CHIP_ID             0x43030b00ull   /* dt: "qcom,chipid = <0x43030b00>"; Linux's a7xx_catalog.c: ".chip_ids = ADRENO_CHIP_IDS(0x43030b00)"; Mesa's freedreno_devices.py: FD735 */
#define GPU_ADDRESSES_START     0x50000000ull   /* above everything the steps use (the picture's is 0x41000000); below 4 GB, as Linux keeps them */
#define GPU_ADDRESSES_SIZE      0xb0000000ull
#define GPU_FENCE_AT            0x040           /* of the scratch page: the number of the last submission done */
#define GPU_PROGRESS_AT         0x080           /* ... how far BR's command processor has come: submission << 16 | buffer << 8 | 1 before it, 2 after */
#define GPU_BV_FENCE_AT         0x0c0           /* ... the number of the last submission the BV thread has been through too */
#define GPU_TIMES_AT            0x400           /* ... and when the core began and ended each of its last submissions */
#define GPU_TIMES               64
#define GPU_HIGHEST_BANK_BIT    16              /* drivers/soc/qcom/ubwc_config.c: "{ .compatible = "qcom,sm7675", .data = &ubwc_4_0_hbb16 }" and "qcom,cliffsp" (the Alldocube U880's root compatible): ".highest_bank_bit = 16" */
#define GPU_UBWC_SWIZZLE        6               /* include/linux/soc/qcom/ubwc.h qcom_ubwc_swizzle for UBWC 4.0: "UBWC_SWIZZLE_ENABLE_LVL2 | UBWC_SWIZZLE_ENABLE_LVL3" (BIT(1) | BIT(2)); the mode (qcom_ubwc_get_ubwc_mode) 0 */
#define GPU_UBWC_MACROTILE      1               /* qcom_ubwc_macrotile_mode: "true for 8-channel", UBWC >= 3.1 */
#define CP_REG_TO_MEM           0x3e
#define CP_INDIRECT_BUFFER      0x3f
#define CP_SCRATCH_REG2         0x0885
#define CP_IB1_BASE             GPU_WORD(0x0928)
#define CP_IB1_REM_SIZE         GPU_WORD(0x092a)
#define CP_IB2_BASE             GPU_WORD(0x092b)
#define CP_IB2_REM_SIZE         GPU_WORD(0x092d)
#define RBBM_NC_MODE_CNTL       GPU_WORD(0x0534)
#define UCHE_MODE_CNTL          GPU_WORD(0x0e01)
#define GRAS_NC_MODE_CNTL       GPU_WORD(0x8602)
#define RB_NC_MODE_CNTL         GPU_WORD(0x8e08)
#define SP_NC_MODE_CNTL         GPU_WORD(0xae02)
#define TPL1_NC_MODE_CNTL       GPU_WORD(0xb604)

extern void HakiosGPUStart(void);       /* iokit/Kernel/BoardGPU.cpp */
extern void hakios_gpu_addresses(uint64_t start, uint64_t size);       /* board/adreno.c: its allocator's range, which touches nothing of the GPU's */
extern void hakios_tl(const char *format, ...) __printflike(1, 2);
extern uint32_t gpu_va, gpu_log;        /* board/adreno.c's boot-args gpu_va and gpu_log, which BoardGPU.cpp reads too */

static bool gpu_kept;
static uint32_t gpu_fence;              /* the number of the last submission */
static uint32_t gpu_recoveries;         /* the 3D core's recoveries in this run (adreno7_gpu_recover): what the port's own parameter 0x100 answers */
static uint32_t gpu_timed;              /* ... of the last whose times have been added up */
static uint64_t gpu_ticks;
static uint32_t gpu_timed_count;
static uint64_t dcvs_ticks;
static uint32_t gpu_timed_by[7];        /* how many under 0.1, 0.25, 0.5, 1, 2, 4 ms, and longer */
bool adreno7_gpu_plain;                            /* the submission being given is hakios-metal's (BoardGPU.cpp) */
static uint32_t gpu_chicken = 1, gpu_chickened;   /* boot-arg gpu_chicken=0: see gpu_chicken_fix */
static uint32_t gpu_chicken_skip;                  /* boot-arg gpu_chicken_skip: see gpu_chicken_fix */
static uint32_t gpu_nop, gpu_nopped;      /* boot-arg gpu_nop: see gpu_chicken_fix */
static uint32_t gpu_wfi = 0;            /* boot-arg gpu_wfi=1: a wait for the pipeline after each command buffer */
/*
 * hakios: boot-arg gpu_ib_time=1: each command buffer of a submission timed on the core -- after it a wait for the pipeline, then the
 * counter into the submission's spare slots (GPU_TIMES' 16 a submission: two were used) -- and said with "tl: q" as "tl: i": how long
 * a submission's time sits in its command buffers, one by one. The first fourteen of a submission alone (a rest frame's has four).
 */
static uint32_t gpu_ib_time = 0;
static uint32_t gpu_exact = 1;          /* boot-arg gpu_exact=0: the core does not wait to be idle before it notes the time */
#define GPU_KEPT_SUBMISSIONS    8
#define GPU_KEPT_COMMANDS       16
static struct {
	uint32_t fence, count;
	uint64_t address[GPU_KEPT_COMMANDS];
	uint32_t words[GPU_KEPT_COMMANDS];
} gpu_sent[GPU_KEPT_SUBMISSIONS];       /* the command buffers of the last submissions, for a report of one that hangs */
/*
 * When each of the last submissions reached the core's doorbell -- the processor's clock, and the core's own read at the same
 * moment (CP_ALWAYS_ON_COUNTER) -- and when a look first saw its end (adreno7_gpu_done): for the report's "how late the core
 * was" (gpu_late, adreno7_gpu_lateness). Each clock is compared with itself only: the two are not known to agree.
 */
struct gpu_when {
	uint32_t fence, count;   /* the submission, and how many command buffers it had */
	uint32_t looked;         /* a look that found its end late has said where the core stood (gpu_stall_look) */
	uint64_t door_ns, counter_ns, noticed_ns;
	uint64_t through_ns;     /* when a look first saw the render thread through the submission's last command buffer */
};
static struct gpu_when gpu_when[GPU_KEPT_SUBMISSIONS];
static uint32_t gpu_seen;                  /* the last number a look saw in the core's fence word */
static uint32_t late_n, seen_n;            /* submissions whose beginning, and whose end, were timed */
static uint64_t late_sum, late_most;       /* the doorbell to the core's first word of it: in all, the longest */
static uint64_t seen_sum, seen_least, seen_most;     /* the core's last word of it to the first look that saw its end */
#define GPU_DUMP_WORDS          4096    /* of one command buffer, at most, in such a report */
#define GPU_DUMP_ALL            24576   /* ... and of all of them */
#define GPU_DUMP_BUFFERS        96      /* ... in so many buffers at most */
/*
 * hakios: boot-arg gpu_dump_at=SECONDS: the first two submissions that come SECONDS after the kernel's start and have
 * gpu_dump_min words (boot-arg, 5000) or more have their command buffers put into the log as a stopped one's are (gpu_dump:
 * the words, the buffers they call and the groups of CP_SET_DRAW_STATE, two levels down), within gpu_dump_words each and
 * gpu_dump_all in all -- for reading what a draw is made of (on the Alldocube U880 the window server's frame at rest is
 * 99 us a draw: runs 235, 238).
 */
static uint32_t gpu_dump_at, gpu_dumped_asked, gpu_dump_min = 5000;
/* hakios: boot-arg gpu_dump_skip=N: of a submission's own command buffers (not of what they call), the words before the Nth are
 * left out: the window server's big one begins with its copies (run 244), and the draws come after them */
static uint32_t gpu_dump_skip;
/* hakios: boot-arg gpu_dump_max=W: ... and of W words at most (a submission of the words of a frame at rest, not a busy one's) */
static uint32_t gpu_dump_max = ~0u;
static void gpu_dump(uint64_t address, uint32_t words, unsigned depth);
static uint32_t gpu_dump_words = GPU_DUMP_WORDS, gpu_dump_all = GPU_DUMP_ALL;
                                        /* boot-args gpu_dump_words=N, gpu_dump_all=N: more of a submission that did not
                                         * come back, for reading where the two threads stopped (the kernel's log keeps its
                                         * last 1 MB: 12,000 words of eight to a line fill a third of it) */
#define SP_VS_BASE              0xa81c
#define SP_PS_BASE              0xa983
#define CP_SDS_BASE             GPU_WORD(0x092e)
#define CP_SDS_REM_SIZE         GPU_WORD(0x0930)
#define CP_MRB_BASE             GPU_WORD(0x0931)
#define CP_MRB_REM_SIZE         GPU_WORD(0x0933)
#define CP_BV_RB_RPTR           GPU_WORD(0x0a66)
#define CP_BV_IB1_BASE          GPU_WORD(0x0a6d)
#define CP_BV_IB1_REM_SIZE      GPU_WORD(0x0a70)
#define CP_BV_IB2_BASE          GPU_WORD(0x0a71)
#define CP_BV_IB2_REM_SIZE      GPU_WORD(0x0a74)
static uint64_t gpu_dumped[GPU_DUMP_BUFFERS];
static uint32_t gpu_dumped_count, gpu_dumped_words;

extern vm_offset_t phystokv(uint64_t pa);

/*
 * How warm it is: the SoC's temperature sensors (dt: tsens0@c228000, tsens1@c229000, tsens2@c22a000, qcom,tsens-v2, each
 * "tsens_tm_physical" first; Linux's tsens-v2.c) each keep their last reading in a status word, the low 12 bits signed
 * in tenths of a degree, bit 21 when there is one (as board/thermal.c reads them on this tablet, read only). Which
 * sensor is which, the tablet's thermal zones say (dt: thermal-zones): "gpuss-0" to "gpuss-3" are tsens1's 8 to 11, and
 * the big CPUs' ("cpu-1-*", "cpu-2-*") tsens0's 3 to 13. The hottest of a range; -273 when none answers.
 */
static struct block tsens0 = { "tsens0", 0x0c228000, 0x200 };     /* the SoC file's thermal { }: tsens0, ... */
static struct block tsens1 = { "tsens1", 0x0c229000, 0x200 };     /* ... tsens1, ... */
#define TSENS_STATUS(sensor)    (0xa0 + 4 * (sensor))            /* as board/thermal.c's TSENS_STATUS */
#define TSENS_VALID             (1u << 21)                       /* ... a reading is there */

static int32_t
tsens_hottest(struct block *b, unsigned first, unsigned last)
{
	int32_t best = -2730;

	need(b);
	for (unsigned s = first; s <= last; s++) {
		for (unsigned again = 0; again < 4; again++) {
			uint32_t status = rd(b->base + TSENS_STATUS(s));

			if (status & TSENS_VALID) {
				int32_t t = (int32_t)(status << 20) >> 20;
				if (t > best) {
					best = t;
				}
				break;
			}
		}
	}
	return best;
}


/*
 * a6xx_set_ubwc_config for this SoC's UBWC 4.0 with highest bank bit 16 (a6xx_gpu.c): "hbb = cfg->highest_bank_bit - 13" (so
 * 3, hbb_hi 0 and hbb_lo 3); the swizzle's levels 2 and 3 on (level2_swizzling_dis 0); the RGB565 predictor on
 * ("rgb565_predicator = cfg->ubwc_enc_version >= UBWC_4_0"); AMSBC on ("cfg->ubwc_enc_version >= UBWC_3_0"); the mode 0 and
 * the 64-byte minimum access length off (UBWC_1_0 only); uavflagprd_inv 2 ("if (adreno_is_a650_family(adreno_gpu) ||
 * adreno_is_a7xx(adreno_gpu)) uavflagprd_inv = 2"); the macrotile mode 1 (8-channel). GRAS_NC_MODE_CNTL is written
 * through the aperture for both pipes there (PIPE_BR and PIPE_BV), and is here without the aperture.
 */
static void
gpu_ubwc(void)
{
	uint32_t hbb = GPU_HIGHEST_BANK_BIT - 13, hbb_hi = hbb >> 2, hbb_lo = hbb & 3;
	uint32_t mode = GPU_UBWC_SWIZZLE & 1, level2_off = !(GPU_UBWC_SWIZZLE & 2);

	put(&gpu, "rb_nc_mode_cntl", RB_NC_MODE_CNTL, level2_off << 12 | 1u << 11 | hbb_hi << 10 | 1u << 4 | hbb_lo << 1 | mode);
	put(&gpu, "tpl1_nc_mode_cntl", TPL1_NC_MODE_CNTL, level2_off << 6 | hbb_hi << 4 | hbb_lo << 1 | mode);
	put(&gpu, "sp_nc_mode_cntl", SP_NC_MODE_CNTL, level2_off << 12 | hbb_hi << 10 | 2u << 4 | hbb_lo << 1 | mode);
	put(&gpu, "gras_nc_mode_cntl", GRAS_NC_MODE_CNTL, hbb_lo << 5);
	put(&gpu, "uche_mode_cntl", UCHE_MODE_CNTL, hbb_lo << 21);
	put(&gpu, "rbbm_nc_mode_cntl", RBBM_NC_MODE_CNTL, GPU_UBWC_MACROTILE);
}

/*
 * Before Mesa: commands of ours, each ending with a wait for the pipeline and a mark, to see whether the
 * pipeline comes back idle from the start of what Mesa does (true: the mark was written).
 */
static bool
gpu_selftest(uint32_t test, const char *what)
{
	volatile uint32_t *mark = (volatile uint32_t *)(core_scratch.memory + GPU_PROGRESS_AT);
	uint32_t waited;

	ring_command(CP_THREAD_CONTROL, 1);
	ring(THREAD_SYNC | THREAD_BR);
	switch (test) {
	case 2:
		ring_event(EVENT_CCU_INVALIDATE_COLOR);
		ring_event(EVENT_CCU_INVALIDATE_DEPTH);
		ring_event(EVENT_LRZ_CACHE_INVALIDATE);
		ring_event(EVENT_CACHE_INVALIDATE);
		break;
	case 3:
		ring_command(CP_SET_MODE, 1);
		ring(0);
		ring_command(CP_THREAD_CONTROL, 1);
		ring(0x08000001);                       /* BR, concurrent binning off: Mesa's */
		break;
	case 4:
		ring_register(0xab1f, 0x01fffeff);      /* SP_UPDATE_CNTL: Mesa's for an A750 (the reference's); this GPU's is not known here */
		break;
	case 5:
		ring_registers(draw_init, sizeof(draw_init) / sizeof(draw_init[0]));
		break;
	}
	ring_command(CP_WAIT_FOR_IDLE, 0);
	ring_command(CP_MEM_WRITE, 3);
	ring(CORE_SCRATCH_ADDRESS + GPU_PROGRESS_AT);
	ring(0);
	ring(0x5e1f0000 | test);
	ring_command(CP_THREAD_CONTROL, 1);
	ring(THREAD_BOTH);
	ring_send();
	for (waited = 0; waited < 1000; waited++) {
		to_memory((vm_offset_t)mark, 4);
		if (*mark == (0x5e1f0000 | test)) {
			break;
		}
		sleep_us(100);
	}
	printf("adreno7: gpu: self-test %u (%s): %s after %u us; status %#x\n", test, what,
	    *mark == (0x5e1f0000 | test) ? "idle" : "NOT IDLE", 100 * waited, rd(gpu.base + RBBM_STATUS));
	return *mark == (0x5e1f0000 | test);
}

/*
 * Mesa's first command buffer, cut short: its first 1, 2, 3... commands copied into the scratch page and run
 * there, each time followed by a wait for the pipeline and a mark, until the pipeline does not come back:
 * the last command copied is the one it stays busy after. boot-arg gpu_bisect=0: not done.
 *
 * Two things it does not do (2026-12-17, run 735). It does not cut at a CP_COND_REG_EXEC: a prefix that ends where the
 * conditional region of one ends leaves the visibility thread skipping over the end of the copy into what follows it in the
 * ring, and the command processor never comes back -- the cut is what stays busy, not the command (Turnip 26.3.2's first
 * command buffer has one, RB_UNKNOWN_8E09 written on the render thread alone: 735 wedged the core at its 73rd command, until
 * the recovery; with the same packet in a whole command buffer, 735 and 736 drew for minutes). The bisect stops before it
 * and says so. And when the pipeline does not come back from a prefix, the core is recovered as after a submission that
 * is never done, that the first real submission not wait behind the bisect's.
 */
static uint32_t gpu_word(uint64_t address);
static void gpu_word_forget(void);
static uint64_t space_phys(const struct gpu_space *space, uint64_t address);
bool adreno7_gpu_recover(void);

#define GPU_BISECT_AT           0xc00           /* of the scratch page: the copy (256 words at most) */
#define CP_COND_REG_EXEC        0x47            /* adreno_pm4.xml; the bisect stops before one (below) */
static uint32_t gpu_bisect = 1;

static void
gpu_bisect_first(uint64_t address, uint32_t words)
{
	volatile uint32_t *copy = (volatile uint32_t *)(core_scratch.memory + GPU_BISECT_AT);
	volatile uint32_t *mark = (volatile uint32_t *)(core_scratch.memory + GPU_PROGRESS_AT);
	uint32_t at = 0, n = 0;

	printf("adreno7: gpu: bisect: Mesa's first command buffer %#llx, %u words, cut short\n", address, words);
	while (at < words && at < (4096 - GPU_BISECT_AT) / 4) {
		uint32_t header = gpu_word(address + 4 * at), length, waited;

		if (header >> 28 == 7 && (header >> 16 & 0x7f) == CP_COND_REG_EXEC) {
			printf("adreno7: gpu: bisect: commands 1 to %u (to word %u) come back idle; a CP_COND_REG_EXEC is at word %u, and "
			    "the bisect stops before it: a cut at the end of what it makes conditional stays busy (%u words not gone "
			    "through)\n", n, at, at, words - at);
			return;
		}
		if (header >> 28 == 4) {
			length = 1 + (header & 0x7f);
		} else if (header >> 28 == 7) {
			length = 1 + (header & 0x3fff);
		} else {
			printf("adreno7: gpu: bisect: not a command at word %u: %08x\n", at, header);
			return;
		}
		if (at + length > (4096 - GPU_BISECT_AT) / 4) {
			return;
		}
		for (uint32_t i = 0; i < length; i++) {
			copy[at + i] = gpu_word(address + 4 * (at + i));
		}
		at += length;
		n++;
		to_memory((vm_offset_t)copy, 4 * at);
		ring_command(CP_THREAD_CONTROL, 1);
		ring(THREAD_SYNC | THREAD_BOTH);
		ring_command(CP_INDIRECT_BUFFER, 3);
		ring(CORE_SCRATCH_ADDRESS + GPU_BISECT_AT);
		ring(0);
		ring(at);
		ring_command(CP_THREAD_CONTROL, 1);
		ring(THREAD_SYNC | THREAD_BR);
		ring_command(CP_WAIT_FOR_IDLE, 0);
		ring_command(CP_MEM_WRITE, 3);
		ring(CORE_SCRATCH_ADDRESS + GPU_PROGRESS_AT);
		ring(0);
		ring(0xb15e0000 | n);
		ring_command(CP_THREAD_CONTROL, 1);
		ring(THREAD_BOTH);
		ring_send();
		for (waited = 0; waited < 500; waited++) {
			to_memory((vm_offset_t)mark, 4);
			if (*mark == (0xb15e0000 | n)) {
				break;
			}
			sleep_us(100);
		}
		printf("adreno7: gpu: bisect: commands 1 to %u (to word %u; the last: %08x %08x %08x %08x): %s; status %#x\n", n, at,
		    copy[at - length], length > 1 ? copy[at - length + 1] : 0, length > 2 ? copy[at - length + 2] : 0,
		    length > 3 ? copy[at - length + 3] : 0, *mark == (0xb15e0000 | n) ? "idle" : "NOT IDLE",
		    rd(gpu.base + RBBM_STATUS));
		if (*mark != (0xb15e0000 | n)) {
			printf("adreno7: gpu: bisect: the core is recovered for it not to be left busy\n");
			adreno7_gpu_recover();
			return;
		}
	}
	printf("adreno7: gpu: bisect: the whole of it comes back idle\n");
}

/* After step 21: the GPU stays on, and the service is started. */
static void
gpu_keep(void)
{
	step = 0;
	if (gpu_selftest(1, "a wait, before the UBWC registers")) {
		gpu_ubwc();
		(void)(gpu_selftest(1, "a wait") && gpu_selftest(2, "Mesa's cache invalidations") &&
		    gpu_selftest(3, "Mesa's CP_SET_MODE and CP_THREAD_CONTROL") && gpu_selftest(4, "Mesa's SP_UPDATE_CNTL") &&
		    gpu_selftest(5, "turnip's state of step 23"));
	} else {
		gpu_ubwc();
	}
	bzero((void *)(core_scratch.memory + GPU_FENCE_AT), 4);        /* (not the rest: the core keeps its read position there) */
	bzero((void *)(core_scratch.memory + GPU_TIMES_AT), 16 * GPU_TIMES);
	to_memory(core_scratch.memory, 4096);
	PE_parse_boot_argn("gpu_exact", &gpu_exact, sizeof(gpu_exact));
	PE_parse_boot_argn("gpu_chicken", &gpu_chicken, sizeof(gpu_chicken));
	PE_parse_boot_argn("gpu_chicken_skip", &gpu_chicken_skip, sizeof(gpu_chicken_skip));
	PE_parse_boot_argn("gpu_wfi", &gpu_wfi, sizeof(gpu_wfi));
	PE_parse_boot_argn("gpu_ib_time", &gpu_ib_time, sizeof(gpu_ib_time));
	PE_parse_boot_argn("gpu_nop", &gpu_nop, sizeof(gpu_nop));
	PE_parse_boot_argn("gpu_bisect", &gpu_bisect, sizeof(gpu_bisect));
	PE_parse_boot_argn("gpu_log", &gpu_log, sizeof(gpu_log));
	PE_parse_boot_argn("gpu_dump_words", &gpu_dump_words, sizeof(gpu_dump_words));
	PE_parse_boot_argn("gpu_dump_all", &gpu_dump_all, sizeof(gpu_dump_all));
	PE_parse_boot_argn("gpu_dump_at", &gpu_dump_at, sizeof(gpu_dump_at));
	PE_parse_boot_argn("gpu_dump_min", &gpu_dump_min, sizeof(gpu_dump_min));
	PE_parse_boot_argn("gpu_dump_skip", &gpu_dump_skip, sizeof(gpu_dump_skip));
	PE_parse_boot_argn("gpu_dump_max", &gpu_dump_max, sizeof(gpu_dump_max));
	/* before any client exists: the size of an allocation must not change under a live buffer */
	PE_parse_boot_argn("gpu_va", &gpu_va, sizeof(gpu_va));
	hakios_gpu_addresses(GPU_ADDRESSES_START, GPU_ADDRESSES_SIZE);
	gpu_kept = true;
	{
		/* (hakios, 2026-12-08: the protection of registers against programs as the firmware left it; boot-arg gpu_unprotect=1
		 * switches it off -- nothing is programmed here, and a program's write the firmware's table forbids is refused
		 * silently or halts the command processor (CP_PROTECT_STATUS's ACCESS_VIOLATION: runs 284 and 289)) */
		uint32_t cntl = rd(gpu.base + GPU_WORD(0x084f));
		static uint32_t unprotect;

		PE_parse_boot_argn("gpu_unprotect", &unprotect, sizeof(unprotect));
		printf("adreno7: the registers' protection as the firmware left it: control %#x (%s%s)", cntl, (cntl & 1) ? "on" : "off",
		    (cntl & 2) ? ", a violation faults" : "");
		if (cntl & 1) {
			printf("; the entries:");
			for (uint32_t i = 0; i < 32; i++) {
				printf(" %#x", rd(gpu.base + GPU_WORD(0x0850 + i)));
			}
		}
		printf("\n");
		if (unprotect && (cntl & 3) != 0) {
			wr(gpu.base + GPU_WORD(0x084f), cntl & ~3u);
			printf("adreno7: gpu_unprotect=1: the protection switched off (control now %#x)\n", rd(gpu.base + GPU_WORD(0x084f)));
		}
	}
	printf("adreno7: THE GPU STAYS ON for the system to draw with: the service HakiosGPU (Adreno 732 at %u MHz)\n",
	    gpu_speeds[speed_index].khz / 1000);
	HakiosGPUStart();
}

/* Is this GPU kept for the system (boot-arg gpu=1)? BoardGPU.cpp is told so through hakios_gpu_ready(). */
bool
adreno7_gpu_ready(void)
{
	return gpu_kept;
}

/*
 * The kernel is on its way back to the loader and there is no time for asking (a panic): interrupts are off, and
 * only what keeps the GMU and the 3D core out of memory that is no longer ours is written -- the GMU held in reset,
 * the core's bus halted while its power lasts, each stream sent to fault before its context stops translating (a
 * context with its SCTLR alone cleared has its translation skipped, and what the core or the GMU still writes would
 * go to the physical memory its addresses name: somebody else's after the run). As board/adreno.c's
 * hakios_adreno_quiesce(). Nothing is read but the one word that says whether the 3D core has power.
 */
void
adreno7_gpu_quiesce(void)
{
	if (gmu_runs) {
		wr(gmu.base + GMU_CM3_SYSRESET, 1);
		gmu_runs = false;
	}
	if (core_runs) {
		if (rd(gpucc.base + GPUCC_GX_GDSCR) & GDSC_POWER_ON) {
			core_bus_halt();
		}
		core_runs = false;
	}
	if (gmu_space_is_on) {
		wr(smmu.base + SMMU_SMR(GMU_MATCH), 0);
		wr(smmu.base + SMMU_S2CR(GMU_MATCH), SMMU_S2CR_FAULT);
		wr(smmu.base + smmu_context(&gmu_space) + SMMU_CB_SCTLR, 0);
		gmu_space_is_on = false;
	}
	if (lpac_stream_is_on) {
		wr(smmu.base + SMMU_SMR(LPAC_MATCH), 0);
		wr(smmu.base + SMMU_S2CR(LPAC_MATCH), SMMU_S2CR_FAULT);
		lpac_stream_is_on = false;
	}
	if (core_space_is_on) {
		wr(smmu.base + SMMU_SMR(CORE_MATCH), 0);
		wr(smmu.base + SMMU_S2CR(CORE_MATCH), SMMU_S2CR_FAULT);
		wr(smmu.base + smmu_context(&core_space) + SMMU_CB_SCTLR, 0);
		core_space_is_on = false;
	}
	if (second_space_is_on) {
		wr(smmu.base + SMMU_SMR(LPAC_MATCH), 0);
		wr(smmu.base + SMMU_S2CR(LPAC_MATCH), SMMU_S2CR_FAULT);
		wr(smmu.base + smmu_context(&second_space) + SMMU_CB_SCTLR, 0);
		second_space_is_on = false;
	}
}

/* Once a minute, while the GPU is kept (loader_return.c's memory report, through hakios_adreno_minute()): how warm it is. */
void
adreno7_gpu_minute(void)
{
	int32_t tenths;

	if (!gpu_kept || tsens1.base == 0) {
		return;
	}
	tenths = tsens_hottest(&tsens1, 8, 11);
	printf("adreno7: the GPU's sensors (tsens1's 8 to 11: gpuss-0 to gpuss-3): the hottest %d.%d degrees; its clock is set to %u MHz\n",
	    tenths / 10, tenths % 10 < 0 ? -(tenths % 10) : tenths % 10, gpu_speeds[speed_index].khz / 1000);
}

/* The run is about to end in order (hakios_adreno_stop()): what the core was given it finishes, then everything is undone. */
void
adreno7_gpu_stop(void)
{
	uint32_t waited = 0;

	if (!gpu_kept) {
		return;
	}
	gpu_kept = false;
	while (!adreno7_gpu_done(gpu_fence) && waited < 5000) {
		sleep_us(100);
		waited++;
	}
	printf("adreno7: the run is about to end: the GPU is given back (%s after %u us)\n",
	    adreno7_gpu_done(gpu_fence) ? "it had finished what it was given" : "STILL AT WORK", 100 * waited);
	undo();
}

/* The answers to msm's GET_PARAM (Linux's adreno_get_param for this GPU; the numbers are msm_drm.h's). */
bool
adreno7_gpu_parameter(uint32_t which, uint64_t *value)
{
	switch (which) {
	case 0x01:                              /* GPU_ID: none, the chip ID says it */
	case 0x06:                              /* GMEM_BASE: 0 from the A650 on */
	case 0x08:                              /* PP_PGTABLE */
	case 0x09:                              /* FAULTS */
	case 0x0a:                              /* SUSPENDS */
	case 0x11:                              /* RAYTRACING: not offered */
		*value = 0;
		return true;
	case 0x02:                              /* GMEM_SIZE */
		*value = GMEM_SIZE;
		return true;
	case 0x03:                              /* CHIP_ID, with the speed bin above it */
		*value = GPU_CHIP_ID | (uint64_t)speed_bin << 32;
		return true;
	case 0x04:                              /* MAX_FREQ */
		*value = gpu_speeds[speed_index].khz * 1000ull;
		return true;
	case 0x05:                              /* TIMESTAMP */
		*value = mach_absolute_time();
		return true;
	case 0x07:                              /* PRIORITIES */
		*value = 1;
		return true;
	case 0x10:                              /* HIGHEST_BANK_BIT */
		*value = GPU_HIGHEST_BANK_BIT;
		return true;
	case 0x12:                              /* UBWC_SWIZZLE */
		*value = GPU_UBWC_SWIZZLE;
		return true;
	case 0x13:                              /* MACROTILE_MODE */
		*value = GPU_UBWC_MACROTILE;
		return true;
	case 0x14:                              /* UCHE_TRAP_BASE */
		*value = UCHE_TRAP_ADDRESS;
		return true;
	/*
	 * 0x100 is not Linux's: the port's own (2026-12-23), how many times the 3D core was recovered in this run
	 * (adreno7_gpu_recover, with boot-arg gpu_recover=1). NativeMetal reads it as its fault count, that a client
	 * learns its lost work for what it is (tools/gpu/native-metal in the port's repository). MSM_PARAM_FAULTS
	 * (0x09) stays 0 as before: Turnip takes any change of it for a device lost.
	 */
	case 0x100:
		*value = gpu_recoveries;
		return true;
	case 0x0e:                              /* VA_START */
	case 0x0f:                              /* VA_SIZE: as board/adreno.c answers them (its gpu_va) */
		if (gpu_va == 0) {
			return false;
		}
		*value = which == 0x0e ? GPU_ADDRESSES_START : GPU_ADDRESSES_SIZE;
		return true;
	default:
		return false;
	}
}

/* One 4K page of ours at an address of the 3D core's; after the last of a buffer's, adreno7_gpu_mapped(). */
bool
adreno7_gpu_map(uint64_t address, uint64_t phys, bool read_only)
{
	return space_map(&core_space, address, phys, PTE_CORE | (read_only ? PTE_READ_ONLY : 0));
}

/*
 * The SMMU told to forget what it knows of the 3D core's context; false if it did not say so within 10 ms (as
 * board/adreno.c's). With the GPU given back its registers are not touched, and it says true.
 */
static bool
gpu_forget(const char *why)
{
	uint32_t context = smmu_context(&core_space);
	bool forgot;

	if (!gpu_kept) {
		return true;
	}
	wr(smmu.base + context + SMMU_CB_TLBIASID, core_space.context);
	wr(smmu.base + context + SMMU_CB_TLBSYNC, 1);
	for (int i = 0; i < 1000 && (rd(smmu.base + context + SMMU_CB_TLBSTATUS) & 1); i++) {
		spin_us(10);
	}
	forgot = (rd(smmu.base + context + SMMU_CB_TLBSTATUS) & 1) == 0;
	if (!forgot) {
		printf("adreno7: gpu: the SMMU's TLB did not say it had forgotten (%s): status %#x\n", why,
		    rd(smmu.base + context + SMMU_CB_TLBSTATUS));
	}
	return forgot;
}

void
adreno7_gpu_mapped(void)
{
	space_commit(&core_space);
	(void)gpu_forget("a buffer mapped");    /* (step 22 had to: an address seen unmapped may be remembered so) */
}

/* false: the SMMU's TLB did not say it had forgotten them -- the pages are to stay the GPU's, not go back */
bool
adreno7_gpu_unmap(uint64_t address, uint64_t size)
{
	for (uint64_t offset = 0; offset < size; offset += 4096) {
		space_map(&core_space, address + offset, 0, 0);
	}
	space_commit(&core_space);
	return gpu_forget("a buffer unmapped");
}

/* where the command processor is in its two levels of command buffers (the GPU's addresses; 0: in none), as board/adreno.c's */
void
adreno7_gpu_ib(uint64_t ib[2])
{
	ib[0] = rd(gpu.base + CP_IB1_REM_SIZE) != 0 ? (uint64_t)rd(gpu.base + CP_IB1_BASE + 4) << 32 | rd(gpu.base + CP_IB1_BASE) : 0;
	ib[1] = rd(gpu.base + CP_IB2_REM_SIZE) != 0 ? (uint64_t)rd(gpu.base + CP_IB2_BASE + 4) << 32 | rd(gpu.base + CP_IB2_BASE) : 0;
}

/* How far the 3D core has got. */
#define CP_CHICKEN_DBG          GPU_WORD(0x0841) /* adreno/a6xx.xml: the render thread's command processor: what it waits on */
#define CP_BV_CHICKEN_DBG       GPU_WORD(0x0ada) /* ... and the visibility thread's (A7XX) */

/*
 * A submission the render thread has been through (the progress word after its last command buffer, gpu_progress) whose end
 * is still not written 10 ms later -- run 188's "ends first seen 26 to 87 ms after the submission's last word": said once for
 * that submission, where the two threads of the command processor stand: each one's read pointer into the ring, the word there
 * and the four before it and the three after, the scratch words, the two "chicken" words, and the core's own end of it.
 * (A look 30 ms after the doorbell, as run 189 had it, found the render thread still drawing in the first command buffer of a
 * frame that takes it 20 to 50 ms: every one of the 21 looks was of a frame at work.)
 */
static void
gpu_stall_look(struct gpu_when *w, uint32_t fence, uint32_t done)
{
	uint64_t ns, now = mach_absolute_time(), end;
	const uint32_t *ring = (const uint32_t *)core_ring.memory;
	uint32_t br, bv;

	w->looked = 1;
	to_memory(core_scratch.memory, 4096);
	br = rd(gpu.base + CP_RB_RPTR);
	bv = rd(gpu.base + CP_BV_RB_RPTR);
	end = *(volatile uint64_t *)(core_scratch.memory + GPU_TIMES_AT + 16 * (fence % GPU_TIMES) + 8);
	absolutetime_to_nanoseconds(now, &ns);
	printf("adreno7: the render thread is through submission %u (%u command buffers) and %llu us later its end is still not "
	    "written (the core's word says %u, the visibility thread's %u): the render thread has read up to ring word %u, there and "
	    "around it %#x %#x %#x %#x | %#x %#x %#x %#x (written up to %u), the visibility thread up to %u; the command processors' "
	    "words: %#x, and the visibility thread's %#x\n", fence, w->count, (ns - w->through_ns) / 1000, done,
	    *(volatile uint32_t *)(core_scratch.memory + GPU_BV_FENCE_AT), br % RING_WORDS, ring[(br + RING_WORDS - 4) % RING_WORDS],
	    ring[(br + RING_WORDS - 3) % RING_WORDS], ring[(br + RING_WORDS - 2) % RING_WORDS], ring[(br + RING_WORDS - 1) % RING_WORDS],
	    ring[br % RING_WORDS], ring[(br + 1) % RING_WORDS], ring[(br + 2) % RING_WORDS], ring[(br + 3) % RING_WORDS], ring_at,
	    bv % RING_WORDS, rd(gpu.base + CP_CHICKEN_DBG), rd(gpu.base + CP_BV_CHICKEN_DBG));
}

bool
adreno7_gpu_done(uint32_t fence)
{
	volatile uint32_t *word = (volatile uint32_t *)(core_scratch.memory + GPU_FENCE_AT);
	uint32_t done;

	to_memory((vm_offset_t)word, 4);
	done = *word;
	if ((int32_t)(done - fence) < 0) {
		struct gpu_when *w = &gpu_when[fence % GPU_KEPT_SUBMISSIONS];

		/* (the progress word is the core's own: made clean and read as the fence word above was) */
		if (w->fence == fence && w->count != 0 && !w->looked) {
			to_memory(core_scratch.memory + GPU_PROGRESS_AT, 4);
			if (*(volatile uint32_t *)(core_scratch.memory + GPU_PROGRESS_AT) == (fence << 16 | w->count << 8 | 2)) {
				uint64_t ns;

				absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
				if (w->through_ns == 0) {
					w->through_ns = ns;
				} else if (ns - w->through_ns >= 10ull * NSEC_PER_MSEC) {
					gpu_stall_look(w, fence, done);
				}
			}
		}
	}
	if (done != gpu_seen) {
		/* a submission's end seen for the first time: the moment is its "seen" (gpu_late) */
		struct gpu_when *w = &gpu_when[done % GPU_KEPT_SUBMISSIONS];

		gpu_seen = done;
		if (w->fence == done && w->noticed_ns == 0) {
			absolutetime_to_nanoseconds(mach_absolute_time(), &w->noticed_ns);
		}
	}
	return (int32_t)(done - fence) >= 0;
}

uint32_t
adreno7_gpu_last(void)
{
	return gpu_fence;
}

/*
 * Mesa 25.0.7's gallium driver sets some of the A750's registers otherwise than turnip (and newer Mesa) do,
 * and turnip's values are those of step 23, whose triangle is drawn. A trial: those registers are given
 * turnip's values in the command buffers Mesa gives (and those they call) before they go.
 * boot-arg gpu_chicken=0: left as they are. gpu_chicken_skip=MASK leaves some of them as Mesa has them: bit N,
 * entry N of the table below (2, RB_CCU_CNTL: turnip's 0x68 turns on concurrent resolves, which 25.0.7 does
 * not wait for); bit 4, CACHE_FLUSH_TS.
 */
static const struct {
	uint32_t reg, value;
	const char *name;
} gpu_turnip[] = {
	{ 0xae08, 0x00400400, "SP_CHICKEN_BITS_1" },    /* Mesa 26.2.5's for this GPU (freedreno_devices.py, FD735); the reference's, an A750's, 0x00400000 */
	{ 0x8e07, 0x00000068, "RB_CCU_CNTL" },          /* 25.0.7: 0x1 */
	{ 0xa009, 0x00000003, "VFD_MODE_CNTL" },        /* 25.0.7: 0x1 */
	{ 0x8e09, 0x00000007, "RB_UNKNOWN_8E09" },      /* 25.0.7: 0x4 */
};

/* A word of the core's memory written by us (true: it was there to write). */
static bool
gpu_put(uint64_t address, uint32_t value)
{
	uint64_t phys = space_phys(&core_space, address);
	volatile uint32_t *word = (volatile uint32_t *)(phys != 0 ? phystokv(phys) : 0);

	if (word == NULL) {
		return false;
	}
	*word = value;
	to_memory((vm_offset_t)word, 4);
	return true;
}

/*
 * boot-arg gpu_nop: to find what in Mesa's command buffers leaves the pipeline busy, commands of theirs
 * become CP_NOPs of the same length: 1, CP_SET_AMBLE; 2, the calls of other command buffers but the first
 * (the blits, the draws); 4, the first such call (the state Mesa restores).
 */
#define CP_NOP                  0x10
#define CP_SET_AMBLE            0x55
static void gpu_chicken_fix(uint64_t address, uint32_t words, unsigned depth, const char *what);

static void
gpu_chicken_fix(uint64_t address, uint32_t words, unsigned depth, const char *what)
{
	uint32_t calls = 0;

	for (uint32_t at = 0; at < words && at < GPU_DUMP_WORDS;) {
		uint32_t header = gpu_word(address + 4 * at), count;

		if (header >> 28 == 4) {
			uint32_t reg = header >> 8 & 0x7ffff, n = header & 0x7f;

			for (unsigned j = 0; j < sizeof(gpu_turnip) / sizeof(gpu_turnip[0]); j++) {
				uint64_t where = address + 4 * (at + 1 + gpu_turnip[j].reg - reg);
				uint64_t phys;
				volatile uint32_t *word;

				if ((gpu_chicken_skip & 1u << j) || gpu_turnip[j].reg < reg || gpu_turnip[j].reg >= reg + n ||
				    gpu_word(where) == gpu_turnip[j].value) {
					continue;
				}
				phys = space_phys(&core_space, where);
				word = (volatile uint32_t *)(phys != 0 ? phystokv(phys) : 0);
				if (word == NULL) {
					continue;
				}
				if (gpu_chickened++ < 16) {
					printf("adreno7: gpu: %s: %#x -> %#x in %#llx\n", gpu_turnip[j].name, *word, gpu_turnip[j].value,
					    address + 4 * at);
				}
				*word = gpu_turnip[j].value;
				to_memory((vm_offset_t)word, 4);
			}
			at += 1 + n;
			continue;
		}
		if (header >> 28 != 7) {
			break;
		}
		count = header & 0x3fff;
		if (depth > 0 && gpu_nop != 0) {
			uint32_t command = header >> 16 & 0x7f;
			bool call = command == CP_INDIRECT_BUFFER && count == 3;
			bool nop = (command == CP_SET_AMBLE && (gpu_nop & 1)) || (call && calls > 0 && (gpu_nop & 2)) ||
			    (call && calls == 0 && (gpu_nop & 4));

			calls += call;
			if (nop && gpu_put(address + 4 * at, 7u << 28 | count | odd_parity(count) << 15 | CP_NOP << 16 |
			    odd_parity(CP_NOP) << 23)) {
				if (gpu_nopped++ < 16) {
					printf("adreno7: gpu: command %#x of %u words at %#llx made a CP_NOP\n", command, count, address + 4 * at);
				}
				at += 1 + count;
				continue;
			}
		}
		if (!(gpu_chicken_skip & 16) && (header >> 16 & 0x7f) == CP_EVENT_WRITE && count >= 1 && (gpu_word(address + 4 * (at + 1)) & 0xff) == 0x04) {
			/*
			 * CACHE_FLUSH_TS, the A6xx's event for a number written once the caches are clean: Mesa 25.0.7
			 * ends each of its command buffers with one. On the A7xx Linux and newer Mesa use CACHE_CLEAN.
			 */
			uint64_t phys = space_phys(&core_space, address + 4 * (at + 1));
			volatile uint32_t *word = (volatile uint32_t *)(phys != 0 ? phystokv(phys) : 0);

			if (word != NULL) {
				if (gpu_chickened++ < 16) {
					printf("adreno7: gpu: CACHE_FLUSH_TS -> CACHE_CLEAN in %#llx\n", address + 4 * at);
				}
				*word = (*word & ~0xffu) | EVENT_CACHE_CLEAN;
				to_memory((vm_offset_t)word, 4);
			}
		}
		/*
		 * (hakios, 2026-12-08) bits 8, 16, 32: the draw states, the draws, the state loads -- in the called command buffers too,
		 * where the draws of Gallium's stream are (run 291: the first draw of the reference port's Metal road on this tablet).
		 */
		if (depth == 0 && gpu_nop != 0) {
			uint32_t command = header >> 16 & 0x7f;
			bool nop = (command == 0x43 && (gpu_nop & 8)) || ((command == 0x38 || command == 0x3d) && (gpu_nop & 16)) ||
			    ((command == 0x32 || command == 0x34 || command == 0x36) && (gpu_nop & 32)) ||
			    ((command == 0x5c || command == 0x5d) && (gpu_nop & 128));

			/*
			 * (hakios, 2026-12-08) the groups of CP_SET_DRAW_STATE -- each three words: how many (bits 0 to 7), for which
			 * passes (bits 20 to 22), and the address -- are walked too, that bits 32 and 128 reach what they hold
			 */
			if (command == 0x43 && (gpu_nop & (32 | 128)) != 0) {
				for (uint32_t i = at + 1; i + 2 < at + 1 + count; i += 3) {
					uint32_t n = gpu_word(address + 4 * i) & 0xff;
					uint64_t group = (uint64_t)gpu_word(address + 4 * (i + 2)) << 32 | gpu_word(address + 4 * (i + 1));

					if (n != 0 && (gpu_word(address + 4 * i) >> 20 & 7) != 0) {
						gpu_chicken_fix(group, n, 0, "a draw state");
					}
				}
			}

			if (nop && gpu_put(address + 4 * at, 7u << 28 | count | odd_parity(count) << 15 | CP_NOP << 16 |
			    odd_parity(CP_NOP) << 23)) {
				if (gpu_nopped++ < 16) {
					printf("adreno7: gpu: command %#x of %u words at %#llx (in %s) made a CP_NOP\n", command, count,
					    address + 4 * at, what);
				}
				at += 1 + count;
				continue;
			}
		}
		if (depth > 0 && (header >> 16 & 0x7f) == CP_INDIRECT_BUFFER && count == 3) {
			gpu_chicken_fix((uint64_t)gpu_word(address + 4 * (at + 2)) << 32 | gpu_word(address + 4 * (at + 1)),
			    gpu_word(address + 4 * (at + 3)) & 0xfffff, depth - 1, "a called command buffer");
		}
		at += 1 + count;
	}
}

/* The command processor is to write down where it is (not waiting for the pipeline: as soon as it gets there). */
static void
gpu_progress(uint32_t where)
{
	ring_command(CP_MEM_WRITE, 3);
	ring(CORE_SCRATCH_ADDRESS + GPU_PROGRESS_AT);
	ring(0);
	ring(where);
}

/* The core is to write down what time it is: at one end of submission `fence`. */
static void
ring_time(uint32_t fence, uint32_t end)
{
	ring_command(CP_REG_TO_MEM, 3);
	ring(CP_ALWAYS_ON_COUNTER / 4 | 2u << 18 | 1u << 30);   /* two words, a 64-bit register */
	ring(CORE_SCRATCH_ADDRESS + GPU_TIMES_AT + 16 * (fence % GPU_TIMES) + 8 * end);
	ring(0);
}

/*
 * Of the submission just finished (its times are the core's own clock, at its first word and at its last: ring_time): how
 * long after the doorbell the core came to it, and -- if a look has seen its end already (adreno7_gpu_done) -- how long
 * after its last word that look came. Kept for the next report (adreno7_gpu_lateness).
 */
static void
gpu_late(uint32_t fence, uint64_t began, uint64_t end)
{
	struct gpu_when *w = &gpu_when[fence % GPU_KEPT_SUBMISSIONS];
	uint64_t began_ns = began * 10000 / 192, end_ns = end * 10000 / 192, took;

	if (w->fence != fence || w->counter_ns == 0) {
		return;                 /* (not one that was given while the doorbell was timed) */
	}
	w->fence = 0;
	if (began_ns > w->counter_ns) {
		took = began_ns - w->counter_ns;
		late_n++;
		late_sum += took;
		if (took > late_most) {
			late_most = took;
		}
	}
	if (w->noticed_ns > end_ns) {
		took = w->noticed_ns - end_ns;
		seen_n++;
		seen_sum += took;
		if (took > seen_most) {
			seen_most = took;
		}
		if (seen_least == 0 || took < seen_least) {
			seen_least = took;
		}
	}
}

/* Add up the times of the submissions the core has finished since this was last done. */
static void
gpu_times(void)
{
	volatile uint64_t *times = (volatile uint64_t *)(core_scratch.memory + GPU_TIMES_AT);
	uint32_t done;

	to_memory(core_scratch.memory, 4096);
	done = *(volatile uint32_t *)(core_scratch.memory + GPU_FENCE_AT);
	if (done - gpu_timed > GPU_TIMES) {
		gpu_timed = done - GPU_TIMES;           /* (the older ones have been written over) */
	}
	while (gpu_timed != done) {
		uint32_t slot = ++gpu_timed % GPU_TIMES;

		if (gpu_timed != 0 && times[2 * slot + 1] > times[2 * slot]) {
			static const uint32_t under[6] = { 1920, 4800, 9600, 19200, 38400, 76800 };     /* (19.2 ticks a microsecond) */
			uint64_t ticks = times[2 * slot + 1] - times[2 * slot];
			unsigned by = 0;

			if (gpu_log) {
				hakios_tl("tl: q %u took %llu (ticks %llu to %llu)\n", gpu_timed, ticks * 10 / 192,
				    (unsigned long long) times[2 * slot], (unsigned long long) times[2 * slot + 1]);
				if (gpu_ib_time) {
					/* hakios: each command buffer's time, from the one before it (the first from the submission's first time) */
					const uint32_t sent_at = gpu_timed % GPU_KEPT_SUBMISSIONS;
					const bool kept = gpu_sent[sent_at].fence == gpu_timed && gpu_sent[sent_at].count <= GPU_KEPT_COMMANDS;
					uint64_t before = times[2 * slot];

					for (uint32_t k = 0; k < 14; k++) {
						const uint64_t at = times[2 * slot + 2 + k];

						if (at == 0) {
							break;
						}
						hakios_tl("tl: i %u %u: %u words at %#llx, from the one before %llu us (tick %llu)\n", gpu_timed, k,
						    kept ? gpu_sent[sent_at].words[k] : 0,
						    kept ? (unsigned long long) gpu_sent[sent_at].address[k] : 0ull,
						    (at - before) * 10 / 192, (unsigned long long) at);
						before = at;
					}
				}
			}
			while (by < 6 && ticks >= under[by]) {
				by++;
			}
			gpu_timed_by[by]++;
			gpu_ticks += ticks;
			dcvs_ticks += ticks;
			gpu_timed_count++;
			gpu_late(gpu_timed, times[2 * slot], times[2 * slot + 1]);
		}
	}
}

void
adreno7_gpu_worked(uint64_t *microseconds, uint32_t *submissions, uint32_t by[7])
{
	gpu_times();
	*microseconds = gpu_ticks * 10 / 192;
	*submissions = gpu_timed_count;
	memcpy(by, gpu_timed_by, sizeof(gpu_timed_by));
	bzero(gpu_timed_by, sizeof(gpu_timed_by));
	gpu_ticks = 0;
	gpu_timed_count = 0;
}

/*
 * For the log (BoardGPU.cpp), of the submissions whose times were taken since the last call: how many had their beginning
 * timed and how late the core came to them (in microseconds: the average, the most), and how many had their end seen by a
 * look before their times were taken, and how late that look came (the average, the least, the most). The numbers are given
 * and forgotten; returns the first.
 */
uint32_t
adreno7_gpu_lateness(uint64_t numbers[7])
{
	numbers[0] = late_n;
	numbers[1] = late_n != 0 ? late_sum / late_n / 1000 : 0;
	numbers[2] = late_most / 1000;
	numbers[3] = seen_n;
	numbers[4] = seen_n != 0 ? seen_sum / seen_n / 1000 : 0;
	numbers[5] = seen_most / 1000;
	numbers[6] = seen_least / 1000;
	late_n = seen_n = 0;
	late_sum = late_most = seen_sum = seen_most = seen_least = 0;
	return numbers[0];
}

/*
 * Command buffers for the 3D core to run, in order: each an address and a count of words. As Linux's
 * a7xx_submit puts them in the ring, less what is for concurrent binning (off: step 20), preemption and
 * power collapse, none of which there is here. Returns the submission's number; 0: the ring is full and
 * the core is not reading it.
 */
/*
 * Boot-arg sgpu_dcvs=1: the 3D core's speed follows its load, as msm's devfreq does, from 231 MHz up to sgpu_speed's
 * (the most it may have). Every 50 ms (adreno7_gpu_dcvs, from RedwoodGPU.cpp under its lock): how much of the window
 * the core was at work (its submissions' start-to-end times, gpu_times). Over 80% two speeds up, at once; under 45% two
 * windows running, one down. The GMU is told by the vote it was given at the start (HFI GX_BW_PERF_VOTE, a6xx_hfi_
 * set_freq). (On the reference phone a fixed 903 MHz had it hot as an oven with the desktop idle: the top of this
 * tablet's table is 950 MHz, and sgpu_speed is for measuring, not for keeping on.)
 */
static uint32_t dcvs_on = 0, dcvs_max, dcvs_low;
static uint64_t dcvs_window_start;
static uint64_t dcvs_time_at[GPU_SPEEDS];      /* mach_absolute_time spent at each speed, for the report */
static uint64_t dcvs_last_report, dcvs_since;
static uint32_t dcvs_changes, dcvs_failures;

/*
 * A thermal service's ceiling: the highest index of gpu_speeds DCVS may pick; 0 none. Set from such a service's
 * thread, carried out by the next DCVS window (under the GPU's lock). Only with sgpu_dcvs=1: a fixed sgpu_speed is
 * for measuring and stays as asked. STUB: this tree has no thermal service for this GPU (the reference's
 * bsd/dev/shennong_thermal.c called adreno7_gpu_thermal_cap() and the two speed functions below), so the ceiling
 * stays 0: none.
 */
static volatile uint32_t dcvs_thermal_cap;

void
adreno7_gpu_thermal_cap(uint32_t index)
{
	dcvs_thermal_cap = index;
}

/* for a thermal service's table (none in this tree yet: see above): the speed of index i (kHz, 0 past the end), the index now, the most DCVS may take */
uint32_t
adreno7_gpu_speed_khz(uint32_t index)
{
	return index < GPU_SPEEDS ? gpu_speeds[index].khz : 0;
}

uint32_t
adreno7_gpu_speed_now(uint32_t *most)
{
	if (most != NULL) {
		*most = dcvs_on ? (dcvs_max ? dcvs_max : speed_index) : 0;
	}
	return speed_index;
}

static bool
dcvs_vote(uint32_t index)
{
	uint32_t vote[4] = { 0, 1, index, 0 };
	bool ok;

	hfi_quiet = true;
	ok = hfi_send("a speed", HFI_GX_BW_PERF_VOTE, vote, 4);
	hfi_quiet = false;
	if (ok) {
		speed_index = index;
		dcvs_changes++;
	} else {
		dcvs_failures++;
	}
	return ok;
}

/*
 * The a7xx's performance counters (the reference's table, for an A750; not yet checked against this GPU's), read beside
 * the 5 s DCVS line (boot-arg sgpu_counters=1): what a frame's time goes on, as Qualcomm's profiler and Mesa's
 * fd7_perfcntr.c derive it. Each counter is chosen once by its group's select register (the shader and texture groups'
 * through the BR pipe's aperture, CP_APERTURE_CNTL_HOST, as KGSL writes them) and read as a 64-bit RBBM_PERFCTR pair;
 * the line gives what each counted in the 5 s, against the cycles the GPU was busy (RBBM_STATUS_MASKED). Countables:
 * Mesa's a7xx_perfcntrs.xml; registers: a6xx.xml's A7XX variants.
 */
#define PC_APERTURE             GPU_WORD(0x0a00) /* a6xx.xml:459 CP_APERTURE_CNTL_HOST (A7XX) */
#define PC_CNTL                 GPU_WORD(0x0500) /* :711 RBBM_PERFCTR_CNTL */
static const struct sgpu_counter {
	const char *name;
	uint16_t sel, ctr;              /* the select register and the counter's low word, in words */
	uint8_t countable, br;
} sgpu_counters[] = {
	{ "busy", 0x0507, 0x031c, 6, 0 },               /* RBBM 0: STATUS_MASKED */
	{ "cp", 0x08d1, 0x0302, 2, 0 },                 /* CP 1: BUSY_CYCLES (CP 0 is KGSL's) */
	{ "sp", 0xae80, 0x03a6, 0, 1 },                 /* SP 0: BUSY_CYCLES */
	{ "alu", 0xae81, 0x03a8, 1, 1 },                /* SP 1: ALU_WORKING_CYCLES */
	{ "sp-stall-tp", 0xae82, 0x03aa, 4, 1 },        /* SP 2: STALL_CYCLES_TP */
	{ "sp-noexec", 0xae83, 0x03ac, 7, 1 },          /* SP 3: NON_EXECUTION_CYCLES */
	{ "sp-stall-rb", 0xae84, 0x03ae, 6, 1 },        /* SP 4: STALL_CYCLES_RB */
	{ "waves", 0xae85, 0x03b0, 9, 1 },              /* SP 5: WAVE_CONTEXT_CYCLES */
	{ "icl1-miss", 0xae86, 0x03b2, 52, 1 },         /* SP 6: ICL1_MISSES */
	{ "fs-full", 0xae87, 0x03b4, 40, 1 },           /* SP 7: FS_STAGE_FULL_ALU_INSTRUCTIONS */
	{ "fs-half", 0xae88, 0x03b6, 41, 1 },           /* SP 8: FS_STAGE_HALF_ALU_INSTRUCTIONS */
	{ "pixels", 0xae89, 0x03b8, 101, 1 },           /* SP 9: PIXELS */
	{ "eu-fs", 0xae8a, 0x03ba, 74, 1 },             /* SP 10: ANY_EU_WORKING_FS_STAGE */
	{ "tp", 0xb610, 0x038e, 0, 1 },                 /* TP 0: BUSY_CYCLES */
	{ "tp-l1-req", 0xb611, 0x0390, 6, 1 },          /* TP 1: L1_CACHELINE_REQUESTS */
	{ "tp-l1-miss", 0xb612, 0x0392, 7, 1 },         /* TP 2: L1_CACHELINE_MISSES */
	{ "rb", 0x8e10, 0x03d6, 0, 0 },                 /* RB 0: BUSY_CYCLES */
	{ "rb-starve-sp", 0x8e11, 0x03d8, 5, 0 },       /* RB 1: STARVE_CYCLES_SP */
	{ "rb-stall-ccu", 0x8e12, 0x03da, 44, 0 },      /* RB 2: STALL_CYCLES_CCU */
	{ "rb-stall-hlsq", 0x8e13, 0x03dc, 1, 0 },      /* RB 3: STALL_CYCLES_HLSQ */
	{ "ccu", 0x8e18, 0x035c, 0, 0 },                /* CCU 0: BUSY_CYCLES */
	{ "ccu-blocks", 0x8e19, 0x035e, 4, 0 },         /* CCU 1: COLOR_BLOCKS */
	{ "ccu-partial", 0x8e1a, 0x0360, 7, 0 },        /* CCU 2: PARTIAL_BLOCK_READ */
	{ "ccu-gmem-rd", 0x8e1b, 0x0362, 8, 0 },        /* CCU 3: GMEM_READ */
	{ "ccu-gmem-wr", 0x8e1c, 0x0364, 9, 0 },        /* CCU 4: GMEM_WRITE */
	{ "rb-fifo0-full", 0x8e14, 0x03de, 2, 0 },      /* RB 4: STALL_CYCLES_FIFO0_FULL */
	{ "uche-stall", 0x0e1c, 0x0376, 1, 0 },         /* UCHE 0: STALL_CYCLES_ARBITER */
	{ "rd-ch0", 0x0e1d, 0x0378, 27, 0 },            /* UCHE 1: VBIF_READ_BEATS_CH0 */
	{ "rd-ch1", 0x0e1e, 0x037a, 28, 0 },            /* UCHE 2: VBIF_READ_BEATS_CH1 */
	{ "wr-ch0", 0x0e1f, 0x037c, 52, 0 },            /* UCHE 3: VBIF_WRITE_BEATS_CH0 */
	{ "wr-ch1", 0x0e20, 0x037e, 53, 0 },            /* UCHE 4: VBIF_WRITE_BEATS_CH1 */
};
#define SGPU_COUNTERS (sizeof(sgpu_counters) / sizeof(sgpu_counters[0]))
static uint32_t sgpu_counters_on;
static uint64_t sgpu_counter_last[SGPU_COUNTERS];

static uint64_t
sgpu_counter_read(const struct sgpu_counter *c)
{
	uint32_t hi, lo, again;

	do {
		hi = rd(gpu.base + GPU_WORD(c->ctr + 1));
		lo = rd(gpu.base + GPU_WORD(c->ctr));
		again = rd(gpu.base + GPU_WORD(c->ctr + 1));
	} while (again != hi);
	return (uint64_t)hi << 32 | lo;
}

static void
sgpu_counters_select(void)
{
	wr(gpu.base + PC_CNTL, 1);
	for (uint32_t i = 0; i < SGPU_COUNTERS; i++) {
		const struct sgpu_counter *c = &sgpu_counters[i];

		wr(gpu.base + PC_APERTURE, c->br ? 1u << 12 : 0u);     /* PIPE_BR */
		wr(gpu.base + GPU_WORD(c->sel), c->countable);
		wr(gpu.base + PC_APERTURE, 0);
		sgpu_counter_last[i] = sgpu_counter_read(c);
	}
}

static void
sgpu_counters_report(void)
{
	char line[900];
	size_t used = 0;
	uint64_t d[SGPU_COUNTERS];

	if (!sgpu_counters_on) {
		return;
	}
	for (uint32_t i = 0; i < SGPU_COUNTERS; i++) {
		uint64_t now = sgpu_counter_read(&sgpu_counters[i]);

		d[i] = now >= sgpu_counter_last[i] ? now - sgpu_counter_last[i] : 0;
		sgpu_counter_last[i] = now;
	}
	/* (each against the busy cycles, in hundredths; the beats of 32 bytes as MB/s over the 5 s) */
	used += (size_t)snprintf(line + used, sizeof(line) - used, "busy %llu Mcycles;", (unsigned long long)(d[0] / 1000000));
	for (uint32_t i = 1; i < SGPU_COUNTERS && used + 40 < sizeof(line); i++) {
		if (i == 13 || i == 22) {   /* (in three lines: one too long is cut by the console) */
			printf("adreno7: counters per busy cycle, the last 5 s: %s\n", line);
			used = (size_t)snprintf(line, sizeof(line), "(more)");
		}
		if (sgpu_counters[i].ctr >= 0x0378 && sgpu_counters[i].ctr <= 0x037e) {
			used += (size_t)snprintf(line + used, sizeof(line) - used, " %s %llu MB/s", sgpu_counters[i].name,
			    (unsigned long long)(d[i] * 32 / 5 / 1000000));
		} else {
			used += (size_t)snprintf(line + used, sizeof(line) - used, " %s %llu.%02llu", sgpu_counters[i].name,
			    (unsigned long long)(d[0] ? d[i] / d[0] : 0), (unsigned long long)(d[0] ? d[i] * 100 / d[0] % 100 : 0));
		}
	}
	printf("adreno7: counters per busy cycle, the last 5 s: %s\n", line);
}

/*
 * STUB: the reference asks its thermal service whether a finger is on the glass (shennong_touch_boosted(), a service
 * this tree does not have for the U880): then DCVS goes to its ceiling at once. Here: never boosted.
 */
static bool
adreno7_touch_boosted(void)
{
	return false;
}

void
adreno7_gpu_dcvs(void)
{
	uint64_t now = mach_absolute_time(), window_ns, busy_us, period;
	uint32_t busy, want, top;

	if (!dcvs_on || !adreno7_gpu_ready()) {
		return;
	}
	if (dcvs_window_start == 0) {
		dcvs_window_start = dcvs_last_report = dcvs_since = now;
		dcvs_max = speed_index;
		{
			uint32_t on = 0;

			PE_parse_boot_argn("sgpu_counters", &on, sizeof(on));
			if (on) {
				sgpu_counters_select();
				sgpu_counters_on = 1;
				printf("adreno7: %u performance counters chosen (sgpu_counters=1)\n", (unsigned)SGPU_COUNTERS);
			}
		}
		return;
	}
	gpu_times();
	absolutetime_to_nanoseconds(now - dcvs_window_start, &window_ns);
	if (window_ns < 40 * NSEC_PER_MSEC) {
		return;
	}
	busy_us = dcvs_ticks * 10 / 192;
	dcvs_ticks = 0;
	busy = (uint32_t)(window_ns ? busy_us * 1000 * 100 / window_ns : 0);
	dcvs_time_at[speed_index] += now - dcvs_window_start;
	dcvs_window_start = now;
	want = speed_index;
	top = dcvs_max;
	if (dcvs_thermal_cap != 0 && dcvs_thermal_cap < top) {
		top = dcvs_thermal_cap;
	}
	if (adreno7_touch_boosted()) {
		want = top;                     /* a finger on the glass (the reference's thermal service): the ceiling at once */
		dcvs_low = 0;
	} else if (busy > 80) {
		want = speed_index + 2 > top ? top : speed_index + 2;
		dcvs_low = 0;
	} else if (busy < 45) {
		if (++dcvs_low >= 2 && speed_index > 1) {
			want = speed_index - 1;
			dcvs_low = 0;
		}
	} else {
		dcvs_low = 0;
	}
	if (want > top) {
		want = top;                     /* the thermal ceiling came down: at once */
	}
	if (want != speed_index && dcvs_failures < 8) {
		(void)dcvs_vote(want);
	}
	/* every 5 s: how the time went by speed */
	nanoseconds_to_absolutetime(5 * NSEC_PER_SEC, &period);
	if (now - dcvs_last_report >= period) {
		char line[512];
		size_t used = 0;
		uint64_t all = now - dcvs_since;

		for (uint32_t i = 1; i < GPU_SPEEDS && used + 24 < sizeof(line); i++) {
			if (dcvs_time_at[i] != 0 && all != 0) {
				used += (size_t)snprintf(line + used, sizeof(line) - used, " %u:%llu%%", gpu_speeds[i].khz / 1000,
				    dcvs_time_at[i] * 100 / all);
			}
			dcvs_time_at[i] = 0;
		}
		int32_t tg = tsens_hottest(&tsens1, 8, 11), tc = tsens_hottest(&tsens0, 3, 13);     /* gpuss-0..3; the big CPUs' */
		printf("adreno7: dcvs: the last 5 s by MHz:%s; now %u MHz, %u changes, %u refused; gpu %d.%d C, cpu %d.%d C\n", line,
		    gpu_speeds[speed_index].khz / 1000, dcvs_changes, dcvs_failures, tg / 10, (tg < 0 ? -tg : tg) % 10, tc / 10,
		    (tc < 0 ? -tc : tc) % 10);
		dcvs_changes = 0;
		dcvs_last_report = dcvs_since = now;
		sgpu_counters_report();
	}
}

/* The core's own clock, CP_ALWAYS_ON_COUNTER (the crystal's 19.2 MHz, the one its times are counted in), in nanoseconds. */
static uint64_t
gpu_counter_ns(void)
{
	uint32_t high, low;

	do {
		high = rd(gpu.base + CP_ALWAYS_ON_COUNTER + 4);
		low = rd(gpu.base + CP_ALWAYS_ON_COUNTER);
	} while (high != rd(gpu.base + CP_ALWAYS_ON_COUNTER + 4));
	return (((uint64_t)high << 32) | low) * 10000 / 192;
}

uint32_t
adreno7_gpu_submit(const uint64_t *addresses, const uint32_t *words, uint32_t count)
{
	uint32_t wanted = 64 + 20 * count, room = 0;

	for (int i = 0; i < 20000; i++) {
		room = (ring_taken() + RING_WORDS - ring_at - 1) % RING_WORDS;
		if (room >= wanted) {
			break;
		}
		sleep_us(100);
	}
	if (room < wanted) {
		return 0;
	}
	gpu_times();
	gpu_word_forget();
	/* (not a stream that says it is not Mesa's: hakios-metal's, whose registers are turnip's already; the walk read
	 * every word of it through our page tables, 0.85 ms of each of the window server's submissions) */
	for (uint32_t i = 0; gpu_chicken && !adreno7_gpu_plain && i < count; i++) {
		gpu_chicken_fix(addresses[i], words[i], 1, "a command buffer of the submission");
	}
	if (gpu_bisect && gpu_fence == 0 && count > 0) {
		gpu_bisect_first(addresses[0], words[0]);
	}
	if (++gpu_fence == 0) {
		gpu_fence = 1;
	}
	gpu_sent[gpu_fence % GPU_KEPT_SUBMISSIONS].fence = gpu_fence;
	gpu_sent[gpu_fence % GPU_KEPT_SUBMISSIONS].count = count;
	for (uint32_t i = 0; i < count && i < GPU_KEPT_COMMANDS; i++) {
		gpu_sent[gpu_fence % GPU_KEPT_SUBMISSIONS].address[i] = addresses[i];
		gpu_sent[gpu_fence % GPU_KEPT_SUBMISSIONS].words[i] = words[i];
	}
	/*
	 * Linux's a7xx_submit (a6xx_gpu.c) as it is. The threads in step with BR named (there: a page table switch
	 * is BR's alone; here the time and the two cache invalidations follow under it), then both, then the
	 * command buffers with nothing between them: the thread a command buffer names (CP_THREAD_CONTROL, inside
	 * it) stays named for the next one, which is what Mesa's command buffers are written for -- a Vulkan
	 * command buffer's first buffer names BR with concurrent binning off, and its later buffers say nothing,
	 * being BR's by that. With both named again before every buffer (as this did until run 179) the BV thread
	 * ran every later buffer as well, the blits and the draws twice over, and in the window server's 13th
	 * submission (run 179) it stopped in a blit of one while BR waited at the next buffer's first command for
	 * it to come there: no answer for good, and the screen stopped at that frame.
	 */
	ring_command(CP_THREAD_CONTROL, 1);
	ring(THREAD_SYNC | THREAD_BR);
	ring_time(gpu_fence, 0);
	ring_command(CP_THREAD_CONTROL, 1);
	ring(THREAD_BOTH);
	if (gpu_ib_time && count <= 14) {
		/* hakios: the command buffers' slots no command buffer of this submission will write: zero, that an old submission's
		 * time in them (the slot is one of 64) be not read as this one's */
		for (uint32_t k = 2 + count; k < 16; k++) {
			ring_command(CP_MEM_WRITE, 3);
			ring(CORE_SCRATCH_ADDRESS + GPU_TIMES_AT + 16 * (gpu_fence % GPU_TIMES) + 8 * k);
			ring(0);
			ring(0);
			ring_command(CP_MEM_WRITE, 3);
			ring(CORE_SCRATCH_ADDRESS + GPU_TIMES_AT + 16 * (gpu_fence % GPU_TIMES) + 8 * k + 4);
			ring(0);
			ring(0);
		}
	}
	for (uint32_t i = 0; i < count; i++) {
		gpu_progress(gpu_fence << 16 | (i + 1) << 8 | 1);
		ring_command(CP_INDIRECT_BUFFER, 3);
		ring((uint32_t)addresses[i]);
		ring((uint32_t)(addresses[i] >> 32));
		ring(words[i]);
		if (gpu_wfi) {
			ring_command(CP_WAIT_FOR_IDLE, 0);      /* "past" then says the pipeline has finished it too */
		}
		gpu_progress(gpu_fence << 16 | (i + 1) << 8 | 2);
		if (gpu_ib_time && count <= 14) {
			/* hakios: the pipeline through this one, then the time (the slots after the last command buffer's were put to zero
			 * before the submission's own first time, below) */
			ring_command(CP_WAIT_FOR_IDLE, 0);
			ring_time(gpu_fence, 2 + i);
		}
	}
	if (gpu_exact) {
		ring_command(CP_WAIT_FOR_IDLE, 0);      /* the time is the pipeline's, not the command processor's, which is ahead of it */
	}
	ring_time(gpu_fence, 1);
	/*
	 * The end is Linux's: the number in a scratch register; BR alone, and the two caches forgotten; BV alone,
	 * and a number of its own written once it has been through the command buffers (an event given to both
	 * threads is done by BV as soon as it gets there, ahead of what BR is still drawing: seen, submissions 1
	 * and 2 said done while the core was still in the first); BR alone again, waiting for BV's number before it
	 * writes the submission's; then both, as the next submission finds them.
	 */
	ring_register(CP_SCRATCH_REG2, gpu_fence);
	ring_command(CP_THREAD_CONTROL, 1);
	ring(THREAD_BR);
	ring_event(EVENT_CCU_INVALIDATE_DEPTH);
	ring_event(EVENT_CCU_INVALIDATE_COLOR);
	ring_command(CP_THREAD_CONTROL, 1);
	ring(THREAD_BV);
	ring_command(CP_EVENT_WRITE, 4);
	ring(EVENT_CACHE_CLEAN | EVENT_WRITE_ENABLED);
	ring(CORE_SCRATCH_ADDRESS + GPU_BV_FENCE_AT);
	ring(0);
	ring(gpu_fence);
	ring_command(CP_THREAD_CONTROL, 1);
	ring(THREAD_BR);
	ring_command(CP_WAIT_TIMESTAMP, 4);     /* TS_WAIT_GE_32B | TS_WAIT_RAM, the address, the number */
	ring(0);
	ring(CORE_SCRATCH_ADDRESS + GPU_BV_FENCE_AT);
	ring(0);
	ring(gpu_fence);
	ring_command(CP_EVENT_WRITE, 4);
	ring(EVENT_CACHE_CLEAN | EVENT_WRITE_ENABLED);
	ring(CORE_SCRATCH_ADDRESS + GPU_FENCE_AT);
	ring(0);
	ring(gpu_fence);
	ring_command(CP_THREAD_CONTROL, 1);
	ring(THREAD_BOTH);
	{
		/* the moment of the doorbell, on both clocks: the core's is read first, as it is the one that is slow to read */
		struct gpu_when *w = &gpu_when[gpu_fence % GPU_KEPT_SUBMISSIONS];
		uint64_t counter = gpu_counter_ns();

		absolutetime_to_nanoseconds(mach_absolute_time(), &w->door_ns);
		w->fence = gpu_fence;
		w->count = count;
		w->looked = 0;
		w->counter_ns = counter;
		w->noticed_ns = 0;
		w->through_ns = 0;
	}
	/* (hakios: the two submissions asked for by gpu_dump_at=, put into the log before the doorbell: GPU_DUMP_BUFFERS) */
	if (gpu_dump_at != 0 && gpu_dumped_asked < 2) {
		uint64_t ns = 0, all = 0;

		absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
		for (uint32_t i = 0; i < count; i++) {
			all += words[i];
		}
		if (ns >= (uint64_t) gpu_dump_at * NSEC_PER_SEC && all >= gpu_dump_min && all <= gpu_dump_max) {
			gpu_dumped_asked++;
			gpu_dumped_count = 0;
			gpu_dumped_words = 0;
			printf("adreno7: gpu: submission %u, %u command buffers and %llu words, put into the log (gpu_dump_at=%u):\n",
			    gpu_fence, count, all, gpu_dump_at);
			for (uint32_t i = 0; i < count; i++) {
				gpu_dump(addresses[i], words[i], 2);
			}
			gpu_word_forget();
		}
	}
	ring_send();
	return gpu_fence;
}

/* The memory behind an address of the 3D core's, by our own tables; 0: nothing there. */
static uint64_t
space_phys(const struct gpu_space *space, uint64_t address)
{
	const uint64_t *table = space->root;

	for (int level = 0; level < 3 && table != NULL; level++) {
		uint64_t entry = table[address >> (30 - 9 * level) & 0x1ff];

		if (!(entry & 1)) {
			return 0;
		}
		if (level == 2) {
			return (entry & PTE_ADDRESS) | (address & 0xfff);
		}
		table = NULL;
		for (uint32_t i = 0; i < space->table_count; i++) {
			if (space->tables[i].phys == (entry & PTE_ADDRESS)) {
				table = space->tables[i].table;
			}
		}
	}
	return 0;
}

/*
 * The words of a command buffer, into the log, eight to a line with their offset: for reading the commands
 * of a submission the core did not finish (by Mesa's adreno_pm4.xml) and finding the one it stopped at.
 */
static uint64_t gpu_word_page = ~0ull, gpu_word_line = ~0ull;
static volatile uint8_t *gpu_word_at;

static uint32_t
gpu_word(uint64_t address)
{
	uint64_t page = address & ~0xfffull, line = address & ~63ull;
	volatile uint32_t *word;

	/*
	 * gpu_chicken_fix reads every word of every command buffer of every submission: a walk of the page
	 * tables and a cache line made clean for each word made that most of the time a frame spent in the
	 * kernel. The page last walked and the line last made clean are kept (gpu_word_forget(): anew for
	 * each submission, whose buffers may be at addresses that were others' before).
	 */
	if (page != gpu_word_page) {
		uint64_t phys = space_phys(&core_space, page);

		gpu_word_page = page;
		gpu_word_at = phys != 0 ? (volatile uint8_t *)phystokv(phys) : NULL;
		gpu_word_line = ~0ull;
	}
	if (gpu_word_at == NULL) {
		return 0xdeadbeef;
	}
	word = (volatile uint32_t *)(gpu_word_at + (address & 0xfff));
	if (line != gpu_word_line) {
		to_memory((vm_offset_t)(gpu_word_at + (line & 0xfff)), 64);
		gpu_word_line = line;
	}
	return *word;
}

static void
gpu_word_forget(void)
{
	gpu_word_page = ~0ull;
	gpu_word_line = ~0ull;
	gpu_word_at = NULL;
}

/*
 * ... and, `depth` levels down, the buffers its commands call: CP_INDIRECT_BUFFER's, and the groups of
 * CP_SET_DRAW_STATE (where Mesa keeps a draw's shaders and state), each buffer once.
 */
static void
gpu_dump(uint64_t address, uint32_t words, unsigned depth)
{
	uint32_t line[8];

	gpu_word_forget();

	for (uint32_t i = 0; i < gpu_dumped_count; i++) {
		if (gpu_dumped[i] == address) {
			return;
		}
	}
	if (gpu_dumped_count == GPU_DUMP_BUFFERS || gpu_dumped_words >= gpu_dump_all) {
		if (depth >= 2) {
			/* (hakios: said of a command buffer of the submission's own only: of every buffer they call, a thousand lines
			 * said it once and took the room of the words in the log: run 267) */
			printf("adreno7: gpu:   (no more: %#llx, %u words)\n", address, words);
		}
		return;
	}
	gpu_dumped[gpu_dumped_count++] = address;
	printf("adreno7: gpu:   buffer %#llx, %u words\n", address, words);
	if (depth == 2 && gpu_dump_skip != 0) {
		/* (hakios: from that word on; a buffer shorter than that: nothing of it) */
		if (words > gpu_dump_skip) {
			printf("adreno7: gpu:   (from word %u of %u: the buffer at %#llx)\n", gpu_dump_skip, words, address + 4ull * gpu_dump_skip);
			address += 4ull * gpu_dump_skip;
			words -= gpu_dump_skip;
		} else {
			words = 0;
		}
	}
	if (words > gpu_dump_words) {
		printf("adreno7: gpu:   (the first %u words of %u)\n", gpu_dump_words, words);
		words = gpu_dump_words;
	}
	gpu_dumped_words += words;
	for (uint32_t at = 0; at < words; at += 8) {
		unsigned n = words - at < 8 ? words - at : 8;

		for (unsigned i = 0; i < 8; i++) {
			line[i] = i < n ? gpu_word(address + 4 * (at + i)) : 0xdeadbeef;
		}
		printf("adreno7: ib %#llx+0x%03x: %08x %08x %08x %08x %08x %08x %08x %08x\n", address, 4 * at, line[0], line[1],
		    line[2], line[3], line[4], line[5], line[6], line[7]);
	}
	if (depth == 0) {
		return;
	}
	for (uint32_t at = 0; at < words;) {
		uint32_t header = gpu_word(address + 4 * at), count, command;

		if (header >> 28 == 4) {
			uint32_t reg = header >> 8 & 0x7ffff, n = header & 0x7f;
			static const uint32_t shaders[] = { SP_VS_BASE, SP_PS_BASE };

			for (unsigned j = 0; j < 2; j++) {
				if (reg <= shaders[j] && shaders[j] + 1 < reg + n) {
					uint64_t where = (uint64_t)gpu_word(address + 4 * (at + 2 + shaders[j] - reg)) << 32 |
					    gpu_word(address + 4 * (at + 1 + shaders[j] - reg));

					printf("adreno7: gpu:   shader at %#llx (%s): %08x %08x %08x %08x %08x %08x %08x %08x\n", where,
					    j == 0 ? "vertex" : "fragment", gpu_word(where), gpu_word(where + 4), gpu_word(where + 8),
					    gpu_word(where + 12), gpu_word(where + 16), gpu_word(where + 20), gpu_word(where + 24),
					    gpu_word(where + 28));
				}
			}
			at += 1 + n;
			continue;
		}
		if (header >> 28 != 7) {
			break;                          /* (not a command: what follows is not either) */
		}
		count = header & 0x3fff;
		command = header >> 16 & 0x7f;
		if (command == CP_EVENT_WRITE && count >= 3) {
			uint64_t where = (uint64_t)gpu_word(address + 4 * (at + 3)) << 32 | gpu_word(address + 4 * (at + 2));

			printf("adreno7: gpu:   memory an event writes, %#llx: %08x %08x %08x %08x\n", where, gpu_word(where),
			    gpu_word(where + 4), gpu_word(where + 8), gpu_word(where + 12));
		} else if (command == CP_INDIRECT_BUFFER && count == 3) {
			gpu_dump((uint64_t)gpu_word(address + 4 * (at + 2)) << 32 | gpu_word(address + 4 * (at + 1)),
			    gpu_word(address + 4 * (at + 3)) & 0xfffff, depth - 1);
		} else if (command == CP_SET_DRAW_STATE) {
			for (uint32_t g = 0; g + 3 <= count; g += 3) {
				uint32_t state = gpu_word(address + 4 * (at + 1 + g));
				uint64_t where = (uint64_t)gpu_word(address + 4 * (at + 3 + g)) << 32 |
				    gpu_word(address + 4 * (at + 2 + g));

				if ((state & 0xffff) != 0 && where != 0) {
					gpu_dump(where, state & 0xffff, depth - 1);
				}
			}
		}
		at += 1 + count;
	}
}

/* A submission does not come back: what the 3D core and its SMMU context say. */
void
adreno7_gpu_report(const char *why)
{
	uint32_t done;
	uint64_t ib, bv;

	to_memory(core_scratch.memory, 4096);
	/* (CP_CHICKEN_DBG 0x0841 and CP_BV_CHICKEN_DBG 0x0ada: what each thread's command processor is waiting on) */
	printf("adreno7: gpu: %s: submission %u is the last, the core has done %u (BV %u); ring: read up to %u (by its register %u), "
	    "written up to %u; status %#x, interrupts %#x; command processor: fault %#x, interrupts %#x, protection %#x, "
	    "chicken %#x, BV's %#x\n", why,
	    gpu_fence, *(volatile uint32_t *)(core_scratch.memory + GPU_FENCE_AT),
	    *(volatile uint32_t *)(core_scratch.memory + GPU_BV_FENCE_AT), ring_taken(), rd(gpu.base + CP_RB_RPTR),
	    ring_at, rd(gpu.base + RBBM_STATUS), rd(gpu.base + RBBM_INT_0_STATUS), rd(gpu.base + CP_HW_FAULT),
	    rd(gpu.base + CP_INTERRUPT_STATUS), rd(gpu.base + CP_PROTECT_STATUS), rd(gpu.base + GPU_WORD(0x0841)),
	    rd(gpu.base + GPU_WORD(0x0ada)));
	{
		/* (hakios, 2026-12-08: the registers' protection against programs, never programmed here: said at the start, and here
		 * if a violation is in the status -- CP_PROTECT_CNTL 0x084f, the 32 entries from 0x0850: [31:30] the access allowed,
		 * [17:5] the first register over 32, [4:0] how many dwords less one) */
		uint32_t cntl = rd(gpu.base + GPU_WORD(0x084f));

		if ((cntl & 0xb) != 0 || (rd(gpu.base + CP_PROTECT_STATUS) & 0x400000) != 0) {
			printf("adreno7: gpu:   the registers' protection: control %#x (%s), the entries:", cntl,
			    (cntl & 1) ? "on" : "off");
			for (uint32_t i = 0; i < 32; i++) {
				printf(" %#x", rd(gpu.base + GPU_WORD(0x0850 + i)));
				if ((i & 7) == 7) {
					printf("\n");
					if (i != 31) {
						printf("adreno7: gpu:     ");
					}
				}
			}
		}
	}
	printf("adreno7: gpu:   in the first command buffer at %#llx, %u words to go; in the second at %#llx, %u to go\n",
	    (uint64_t)rd(gpu.base + CP_IB1_BASE + 4) << 32 | rd(gpu.base + CP_IB1_BASE), rd(gpu.base + CP_IB1_REM_SIZE),
	    (uint64_t)rd(gpu.base + CP_IB2_BASE + 4) << 32 | rd(gpu.base + CP_IB2_BASE), rd(gpu.base + CP_IB2_REM_SIZE));
	printf("adreno7: gpu:   status 3 %#x; the ring of the submission: words %u to %u\n", rd(gpu.base + GPU_WORD(0x0213)),
	    ring_taken(), ring_at);
	printf("adreno7: gpu:   status 1 %#x, 2 %#x; draw state at %#llx, %u words to go; memory read at %#llx, %u to go\n",
	    rd(gpu.base + GPU_WORD(0x0211)), rd(gpu.base + GPU_WORD(0x0212)),
	    (uint64_t)rd(gpu.base + CP_SDS_BASE + 4) << 32 | rd(gpu.base + CP_SDS_BASE), rd(gpu.base + CP_SDS_REM_SIZE),
	    (uint64_t)rd(gpu.base + CP_MRB_BASE + 4) << 32 | rd(gpu.base + CP_MRB_BASE), rd(gpu.base + CP_MRB_REM_SIZE));
	{
		volatile uint64_t *times = (volatile uint64_t *)(core_scratch.memory + GPU_TIMES_AT);
		uint32_t slot = (*(volatile uint32_t *)(core_scratch.memory + GPU_FENCE_AT) + 1) % GPU_TIMES;

		uint32_t progress = *(volatile uint32_t *)(core_scratch.memory + GPU_PROGRESS_AT);

		printf("adreno7: gpu:   the next submission's times (written by the core, 0: not): start %#llx, end %#llx\n",
		    times[2 * slot], times[2 * slot + 1]);
		printf("adreno7: gpu:   BR's command processor got to submission %u, %s command buffer %u (%#x)\n", progress >> 16,
		    (progress & 0xff) == 1 ? "into" : "past", progress >> 8 & 0xff, progress);
	}
	printf("adreno7: gpu:   the BV pipe: ring read up to %u (its scratch: %u); first command buffer at %#llx, %u to go; "
	    "second at %#llx, %u to go\n", rd(gpu.base + CP_BV_RB_RPTR),
	    *(volatile uint32_t *)(core_scratch.memory + SCRATCH_BV_RPTR),
	    (uint64_t)rd(gpu.base + CP_BV_IB1_BASE + 4) << 32 | rd(gpu.base + CP_BV_IB1_BASE), rd(gpu.base + CP_BV_IB1_REM_SIZE),
	    (uint64_t)rd(gpu.base + CP_BV_IB2_BASE + 4) << 32 | rd(gpu.base + CP_BV_IB2_BASE), rd(gpu.base + CP_BV_IB2_REM_SIZE));
	step = 0;
	if (space_faulted(&core_space)) {
		wr(smmu.base + smmu_context(&core_space) + SMMU_CB_FSR, SMMU_FSR_ALL);  /* so that the next one shows */
	}
	/*
	 * The command buffers of the submission the core is in: the one with the command buffer it is reading,
	 * or else the one after the last one done.
	 */
	gpu_dumped_count = gpu_dumped_words = 0;
	done = *(volatile uint32_t *)(core_scratch.memory + GPU_FENCE_AT) + 1;
	ib = (uint64_t)rd(gpu.base + CP_IB1_BASE + 4) << 32 | rd(gpu.base + CP_IB1_BASE);
	bv = (uint64_t)rd(gpu.base + CP_BV_IB1_BASE + 4) << 32 | rd(gpu.base + CP_BV_IB1_BASE);
	for (uint32_t k = 0; k < GPU_KEPT_SUBMISSIONS; k++) {
		for (uint32_t i = 0; i < gpu_sent[k].count && i < GPU_KEPT_COMMANDS; i++) {
			uint64_t begin = gpu_sent[k].address[i], end = begin + 4ull * gpu_sent[k].words[i];

			if ((ib >= begin && ib < end) || (bv >= begin && bv < end)) {
				done = gpu_sent[k].fence;
			}
		}
	}
	/*
	 * (hakios, 2026-12-08: the record found for the address a command processor is in may be an older submission's use of it --
	 * the same address, another length: in run 284 a draw's command buffer was shown as the 91 words of an earlier use. So
	 * the buffer is dumped first by its address alone, 512 words of it at most, with those it calls.)
	 */
	if (ib != 0) {
		gpu_dump(ib, 512, 2);
		/*
		 * (hakios, 2026-12-08) and from the 512th word on up to where the command processor stopped -- it had REM_SIZE words
		 * left --, and 128 words after: at most 4096 words of the buffer in all
		 */
		{
			uint32_t rem = rd(gpu.base + CP_IB1_REM_SIZE), words = rem + 128 > 4096 ? 4096 : rem + 128;

			if (words > 512) {
				printf("adreno7: gpu:   the same buffer from its 512th word to where the command processor stopped (%u words left), and 128 after:\n",
				    rem);
				gpu_dump(ib + 4ull * 512, words - 512, 0);
			}
		}
	}
	if (bv != 0 && bv != ib) {
		gpu_dump(bv, 512, 2);
	}
	/*
	 * The buffers the two threads are stopped in come first -- each thread's command buffer by its registers -- that
	 * the limits (gpu_dump_words, gpu_dump_all) leave them whole; then where each thread's second buffer points, 256
	 * words; then the submission's buffers in their order with those they call.
	 */
	for (uint32_t t = 0; t < 2; t++) {
		uint64_t where = t == 0 ? ib : bv;

		if (where == 0 || (t == 1 && where == ib)) {
			continue;               /* (BV in the buffer BR is in: it is dumped once) */
		}
		for (uint32_t k = 0; k < GPU_KEPT_SUBMISSIONS; k++) {
			if (gpu_sent[k].fence != done) {
				continue;
			}
			for (uint32_t i = 0; i < gpu_sent[k].count && i < GPU_KEPT_COMMANDS; i++) {
				if (gpu_sent[k].address[i] == where) {
					printf("adreno7: gpu: submission %u, command buffer %u of %u, where %s is: %#llx, %u words\n", done, i + 1,
					    gpu_sent[k].count, t == 0 ? "BR" : "BV", gpu_sent[k].address[i], gpu_sent[k].words[i]);
					gpu_dump(gpu_sent[k].address[i], gpu_sent[k].words[i], 2);
				}
			}
		}
	}
	{
		uint64_t second[2] = {
			(uint64_t)rd(gpu.base + CP_IB2_BASE + 4) << 32 | rd(gpu.base + CP_IB2_BASE),
			(uint64_t)rd(gpu.base + CP_BV_IB2_BASE + 4) << 32 | rd(gpu.base + CP_BV_IB2_BASE),
		};

		for (uint32_t t = 0; t < 2; t++) {
			if (second[t] != 0 && second[t] != ib && second[t] != bv) {
				printf("adreno7: gpu:   where %s's second buffer points, 256 words:\n", t == 0 ? "BR" : "BV");
				gpu_dump(second[t], 256, 0);
			}
		}
	}
	for (uint32_t k = 0; k < GPU_KEPT_SUBMISSIONS; k++) {
		if (gpu_sent[k].fence != done) {
			continue;
		}
		for (uint32_t i = 0; i < gpu_sent[k].count && i < GPU_KEPT_COMMANDS; i++) {
			printf("adreno7: gpu: submission %u, command buffer %u of %u: %#llx, %u words\n", done, i + 1, gpu_sent[k].count,
			    gpu_sent[k].address[i], gpu_sent[k].words[i]);
			gpu_dump(gpu_sent[k].address[i], gpu_sent[k].words[i], 2);
		}
	}
}

/*
 * boot-arg gpu_recover=1: a core that has stopped answering is reset and given work again, as board/adreno.c's
 * hakios_gpu_recover() does for the A6xx: its bus told to finish and start nothing more,
 * the GMU asked to keep it powered meanwhile, the 3D core's half reset (RBBM_SW_RESET_CMD, a6xx.xml; the
 * A6xx's sequence, Linux's a6xx_gpu_sw_reset), the writes the GMU's fence dropped forgotten and the fence
 * opened, then steps 20 and 21 again -- the registers Linux writes before the command processor starts, the
 * ring from its start, CP_ME_INIT, out of secure mode -- and every submission until the last called done (the
 * word the waiters read set to it: msm_gpu.c's recover_worker does as much with its fence). The GMU itself,
 * its firmware, the SMMU's tables and every buffer in them are left as they are. Without the boot-arg, or past
 * GPU_RECOVERIES in one run, a core that has stopped stays stopped, as before.
 */
#define A7_RBBM_SW_RESET_CMD            GPU_WORD(0x0043)       /* a6xx.xml:806 RBBM_SW_RESET_CMD (A6XX-A7XX) */
#define A7_RBBM_INT_CLEAR_CMD           GPU_WORD(0x0037)       /* :799 RBBM_INT_CLEAR_CMD (A6XX-A7XX); the reference wrote 0x0038, which is RBBM_INT_0_MASK (:801) */
#define A7_GMU_PWR_COL_KEEPALIVE        GMU_WORD(0x1f8c3)       /* a6xx_gmu.xml:150 GMU_GMU_PWR_COL_KEEPALIVE (A6XX-A7XX) */
#define A7_GMU_AHB_FENCE_STATUS_CLR     GMU_WORD(0x23b14)       /* :232 GMU_AHB_FENCE_STATUS_CLR */
#define A7_GPU_RECOVERIES               64

bool
adreno7_gpu_recover(void)
{
	uint32_t enabled = 0, fence_status;
	uint32_t was_step = step, was_newest = newest_step, was_pause = pause_ms;
	bool done;

	if (!PE_parse_boot_argn("gpu_recover", &enabled, sizeof(enabled)) || enabled == 0 || !gpu_kept) {
		return false;
	}
	if (gpu_recoveries >= A7_GPU_RECOVERIES) {
		printf("adreno7: the 3D core has been recovered %u times in this run already: no more\n", gpu_recoveries);
		return false;
	}
	gpu_recoveries++;
	printf("adreno7: recovering the 3D core (%u of at most %u in this run): status %#x, interrupts %#x, ring read up to %u of %u, "
	    "the last submission %u\n", gpu_recoveries, A7_GPU_RECOVERIES, rd(gpu.base + RBBM_STATUS), rd(gpu.base + RBBM_INT_0_STATUS),
	    rd(gpu.base + CP_RB_RPTR), ring_at, gpu_fence);
	step = 0;                               /* (no pauses, nothing new: the steps below are a boot's, done again) */
	newest_step = 0;
	pause_ms = 0;
	wr(gpu.base + CP_SQE_CNTL, 3);
	wr(gmu.base + A7_GMU_PWR_COL_KEEPALIVE, 1);
	core_bus_halt();
	wr(gpu.base + A7_RBBM_SW_RESET_CMD, 1);
	rd(gpu.base + A7_RBBM_SW_RESET_CMD);
	sleep_us(101);
	wr(gpu.base + A7_RBBM_SW_RESET_CMD, 0);
	rd(gpu.base + A7_RBBM_SW_RESET_CMD);
	sleep_us(1);
	fence_status = rd(gmu.base + GMU_AHB_FENCE_STATUS);
	wr(gmu.base + A7_GMU_AHB_FENCE_STATUS_CLR, 7);
	wr(gmu.base + GMU_AO_AHB_FENCE_CTRL, 0);
	wr(gpu.base + A7_RBBM_INT_CLEAR_CMD, rd(gpu.base + RBBM_INT_0_STATUS));
	printf("adreno7: the 3D core's half has been reset: status %#x, interrupts %#x; the GMU had dropped writes of ours: %#x\n",
	    rd(gpu.base + RBBM_STATUS), rd(gpu.base + RBBM_INT_0_STATUS), fence_status);
	core_runs = false;
	done = step_core_start() && step_core_commands();
	wr(gmu.base + A7_GMU_PWR_COL_KEEPALIVE, 0);
	step = was_step;
	newest_step = was_newest;
	pause_ms = was_pause;
	if (!done) {
		printf("adreno7: THE 3D CORE DOES NOT TAKE COMMANDS AGAIN after the reset: it is given up for this run\n");
		return false;
	}
	*(volatile uint32_t *)(core_scratch.memory + GPU_FENCE_AT) = gpu_fence;
	*(volatile uint32_t *)(core_scratch.memory + GPU_BV_FENCE_AT) = gpu_fence;
	to_memory(core_scratch.memory + GPU_FENCE_AT, 4);
	gpu_timed = gpu_fence;
	printf("adreno7: THE 3D CORE IS RECOVERED (%u time%s in this run); submissions up to %u are given up as done\n",
	    gpu_recoveries, gpu_recoveries == 1 ? "" : "s", gpu_fence);
	return true;
}

/* ---- all of it ------------------------------------------------------------------------------------------ */

static bool (*const steps[])(void) = {
	step_outside, step_fuses, step_gpucc, step_cx_power, step_clocks, step_first_words, step_trustzone, step_smmu,
	step_smmu_context, step_gmu_memory, step_gmu_space, step_gmu_firmware, step_rpmh, step_gmu_start, step_hfi_start,
	step_gmu_talk, step_core_power, step_core_space, step_zap_load, step_core_start, step_core_commands,
	step_frame, step_triangle,
};
#define STEP_FIRST_WRITING      4               /* the first of the steps that writes (power); 1 to 3 only read */
#define STEP_CORE_COMMANDS      21              /* the last of the steps that gpu=1 makes: the 3D core takes commands */
static uint32_t keep;                   /* boot-arg sgpu_keep=1: what the steps turned on stays on */

/* Steps 1 to `last`; true when all of them were done. */
static bool
sgpu_run(uint32_t last)
{
	printf("adreno7: Adreno 732 (chip %#llx) of the %s: steps 1 to %u (a pause of %u ms before each access of steps %u to %u; "
	    "%s)\n", GPU_CHIP_ID, hakios_board()->name, last, pause_ms, first_new_step, newest_step,
	    last <= STEP_FIRST_WRITING - 1 && !(last >= 3 && write_asked) ? "read-only: nothing is written" : "steps from 4 on write");
	for (step = 1; step <= last; step++) {
		if (!steps[step - 1]()) {
			printf("adreno7: step %u did not find what it needs: stopping here\n", step);
			return false;
		}
	}
	printf("adreno7: steps 1 to %u done\n", last);
	return true;
}

static void
sgpu_thread(void *parameter, __unused wait_result_t result)
{
	sgpu_run((uint32_t)(uintptr_t)parameter);
	if (!keep) {
		undo();
	}
	thread_terminate(current_thread());
}

/*
 * Boot-arg gpu=1: the GPU started and kept for the system to draw with -- steps 1 to 21, no pauses, nothing
 * said before each access -- here, before the system goes on starting, so that the service is there before
 * the first program looks for it. If a step fails, everything is undone and the system draws with its
 * software renderer. (Every step from 4 on writes: this is the last stage of the plan, for when each step
 * has been seen to work alone.)
 */
static void
gpu_start(void)
{
	pause_ms = 0;
	newest_step = 0;                        /* (no step is new) */
	first_new_step = 1;
	if (sgpu_run(STEP_CORE_COMMANDS) && core_runs) {
		gpu_keep();
		return;
	}
	undo();
	printf("adreno7: THE GPU IS NOT STARTED: step %u failed; the system draws with its software renderer\n", step);
}

/*
 * Is the board the Alldocube U880? Every constant here is that tablet's (its SoC's register offsets, its device
 * tree's addresses): proper board data -- an adreno { } and a gpu { } in its SoC and board files, as board/adreno.c
 * reads -- comes later. board/adreno.c asks this too, to step aside (hakios_adreno_init()).
 */
bool
adreno7_is_board(void)
{
	const struct hakios_board *board = hakios_board();

	return board != NULL && strcmp(board->name, "u880") == 0;
}

/* Where the global clock controller, the command database and the temperature sensors are: the SoC file's clocks { }, rpmh { } and thermal { }. */
static bool
blocks_of_board(void)
{
	const struct hakios_board *board = hakios_board();

	gcc.phys = board->clocks.gcc;
	rsc.phys = board->rpmh.rsc;
	cmd_db_block.phys = CMD_DB_PHYS;
	cmd_db_block.size = CMD_DB_SIZE;
	tsens0.phys = board->thermal.tsens[0];
	tsens1.phys = board->thermal.tsens[1];
	if (gcc.phys == 0 || cmd_db_block.phys == 0 || cmd_db_block.size == 0) {
		printf("adreno7: the board's files do not say where the global clock controller and the command database are "
		    "(clocks { gcc }, rpmh { cmd-db }): nothing is touched\n");
		return false;
	}
	return true;
}

/*
 * The firmware the steps asked for is in the small image, or nothing is started: else the steps would write for
 * seven steps (4 to 10) and stop at the first file. A file is looked for without a word.
 */
static bool
firmware_there(uint32_t last, bool kept)
{
	static const struct { uint32_t step; const char *name; } files[] = {
		{ 11, "gen71100_gmu.bin" }, { 18, "gen71100_sqe.fw" }, { 19, "gen71100_zap.mbn" },
	};
	const char *missing = NULL;
	uint64_t size;

	for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]) && missing == NULL; i++) {
		if ((kept || last >= files[i].step) && hakios_image_file("fw", files[i].name, &size, NULL) == NULL) {
			missing = files[i].name;
		}
	}
	if (missing == NULL) {
		return true;
	}
	printf("adreno7: the small image has no fw/%s (the tablet's /vendor/firmware/%s goes into fw-gpu/, and userland/build.sh "
	    "puts it into fw/): nothing is started\n", missing, missing);
	return false;
}

void
adreno7_init(void)
{
	uint32_t last = 0, by_itself = 0;
	thread_t thread;

	PE_parse_boot_argn("gpu", &by_itself, sizeof(by_itself));
	if ((!PE_parse_boot_argn("sgpu", &last, sizeof(last)) || last == 0) && !by_itself) {
		return;
	}
	if (!adreno7_is_board()) {
		if (!by_itself) {
			printf("adreno7: this is \"%s\", not the Alldocube U880: the GPU steps are for that tablet only\n",
			    hakios_board() != NULL ? hakios_board()->name : "no board");
		}
		return;
	}
	if (!blocks_of_board()) {
		return;
	}
	PE_parse_boot_argn("sgpu_dcvs", &dcvs_on, sizeof(dcvs_on));
	if (PE_parse_boot_argn("sgpu_speed", &speed_index, sizeof(speed_index)) && (speed_index == 0 || speed_index >= GPU_SPEEDS)) {
		speed_index = 1;
	}
	{
		uint32_t coherent = 0;

		if (PE_parse_boot_argn("gpu_coherent", &coherent, sizeof(coherent)) && coherent != 0) {
			gCorePTE |= PTE_CACHED;
			if (coherent >= 3) {
				gCorePTE = (gCorePTE & ~PTE_SHARED) | PTE_INNER;
			}
			printf("adreno7: gpu_coherent=%u: the 3D core's pages are mapped cacheable (memory attribute 1%s)%s\n", coherent,
			    coherent >= 3 ? ", inner shareable: Linux's IOMMU_CACHE" : "",
			    coherent >= 2 ? ", and the service pushes nothing out of the processor's cache per submission" : "");
		}
	}
	PE_parse_boot_argn("sgpu_write", &write_asked, sizeof(write_asked));
	PE_parse_boot_argn("sgpu_rails", &rails_asked, sizeof(rails_asked));
	PE_parse_boot_argn("sgpu_fuses", &fuses_asked, sizeof(fuses_asked));
	PE_parse_boot_argn("sgpu_gmu_xo", &gmu_from_xo, sizeof(gmu_from_xo));
	if (PE_parse_boot_argn("sgpu_stream1", &stream1, sizeof(stream1)) && stream1 > 2) {
		printf("adreno7: sgpu_stream1=%u is not 0, 1 or 2: taken as 0\n", stream1);
		stream1 = 0;
	}
	if (by_itself) {
		if (!firmware_there(STEP_CORE_COMMANDS, true)) {
			return;
		}
		gpu_start();
		return;
	}
	if (last > sizeof(steps) / sizeof(steps[0])) {
		last = sizeof(steps) / sizeof(steps[0]);
	}
	if (!firmware_there(last, false)) {
		return;
	}
	newest_step = last;
	if (!PE_parse_boot_argn("sgpu_new", &first_new_step, sizeof(first_new_step)) || first_new_step == 0 ||
	    first_new_step > last) {
		first_new_step = last;
	}
	PE_parse_boot_argn("sgpu_pause", &pause_ms, sizeof(pause_ms));
	PE_parse_boot_argn("sgpu_keep", &keep, sizeof(keep));
	if (kernel_thread_start(sgpu_thread, (void *)(uintptr_t)last, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "adreno7");
		thread_deallocate(thread);
	}
}
