/*
 * The camera blocks of the 8650 generation (2026-12-12; the Alldocube U880's SM7675: the SoC file's camera { } generation = 1),
 * as Linux drives them for the SM8650 -- the tablet's mainline port names its camss "qcom,sm7675-camss" with the SM8650's
 * resources --, read out of the port's tree and written here in its drivers' order:
 *
 *   the rails   camcc-sm8650.c's probe votes vdd_mm, vdd_mxc and vdd_mx (the SoC's mmcx.lvl, mxc.lvl, mx.lvl) at SVS
 *   PLL0        a Lucid Ole (clk-alpha-pll.c: the registers of CLK_ALPHA_PLL_TYPE_LUCID_OLE, enabled as clk_alpha_pll_lucid_evo_ops
 *               does), as cam_cc_pll0_config and cam_cc_pll0_out_even have it
 *   CSID-lite   camss-csid-gen3.c (csid_ops_gen3): RDI 0's path for the payload only, a frame's end told at the CSID (BUF_DONE),
 *               the registers updated by RUP_AUP -- there is no test pattern generator in that driver for this generation
 *   VFE-lite    camss-vfe-gen3.c (vfe_ops_gen3; the 780's places for a lite VFE: the bus at 0x200, the image address and the
 *               frame increment in units of 256 bytes, the write master 0 of a lite VFE is RDI 0's)
 *   CSIPHY      camss-csiphy-3ph-1-0.c: the 2-phase D-PHY of "GEN2 2.2.0" (lane_regs_sm8650), its common registers at 0x1000,
 *               the settle count of csiphy_settle_cnt_calc() for a 400 MHz timer clock
 *
 * Included by board/camera.c where it has its registers' helpers, the rails' and the SMMU's: everything here is camera.c's to
 * call, by the generation. Nothing of the 7280's way is changed: the driver goes on as it was where the generation is 0.
 */
#ifndef HAKIOS_CAMERA_8650_H
#define HAKIOS_CAMERA_8650_H

/* ---- the rails ---------------------------------------------------------------------------------------- */

/*
 * Linux's camcc votes the three at SVS and holds them (clk_vdd_proxy_vote() at the probe, given back at its sync_state). mmcx
 * and mxc are voted here at 0x180, the level the stock holds them at from its own boot on, as the video decoder's driver votes
 * them (board/iris_hw.c); and as that driver leaves them (iris_rails_back=0), nothing is given back while the system runs: these
 * rails are the display controller's and the GPU's too (the GPU's driver votes mxc.lvl at NOM), and a vote is one value for a rail
 * in a slot set -- giving ours back would give theirs back. (The way back to the loader resets the sequencer's callers anyway.)
 */
static bool
rails_8650(bool on)
{
	static const char *const names[3] = { "mmcx.lvl", "mxc.lvl", "mx.lvl" };
	static const uint32_t levels[3] = { 0x180, 0x180, CX_LEVEL };    /* SVS: 128 */
	uint32_t addresses[3], values[3];
	enum rpmh_sent sent;

	if (!on) {
		say("camera: RPMh's mmcx.lvl, mxc.lvl and mx.lvl are left as they were voted (the display controller's and the GPU's "
		    "rails too)\n");
		return true;
	}
	for (unsigned r = 0; r < 3; r++) {
		int position = rail_position(names[r], levels[r], &addresses[r]);

		if (position < 0) {
			say("camera: RPMh has no position for %s at %#x\n", names[r], levels[r]);
			return false;
		}
		values[r] = (uint32_t)position;
	}
	sent = rpmh_write(3, addresses, values);
	say("camera: RPMh %s mmcx.lvl (%#x) %#x, mxc.lvl (%#x) %#x and mx.lvl (%#x) %#x\n",
	    sent == RPMH_DONE ? "took" : sent == RPMH_NOT_SENT ? "WAS NOT ASKED FOR" : "DID NOT SAY IT TOOK",
	    addresses[0], values[0], addresses[1], values[1], addresses[2], values[2]);
	return sent == RPMH_DONE;
}

/*
 * The CSI receivers' supplies (the SoC file's csiphy-supplies: on the U880 pmxr2230_l2 at 880 mV and pmxr2230_l4 at 1200 mV, the
 * vdd-csiphy01-0p9 and -1p2 of Linux's camss, which holds them from its probe on): voted for as a sensor's are, and given back.
 */
static uint32_t csiphy_rail_at[3];

static bool
csiphy_rails(bool on)
{
	uint32_t addresses[9], values[9];
	unsigned n = 0, count = CAMERA.csiphy_supply_count < 3 ? CAMERA.csiphy_supply_count : 3;
	enum rpmh_sent sent;

	for (unsigned r = 0; r < count; r++) {
		uint16_t levels[1];
		unsigned level_count;

		if (on) {
			csiphy_rail_at[r] = rpmh_resource(CAMERA.csiphy_supplies[r].name, levels, 1, &level_count);
			if (csiphy_rail_at[r] == 0) {
				say("camera: RPMh has no %s (the CSI receivers' supply)\n", CAMERA.csiphy_supplies[r].name);
				return false;
			}
			addresses[n] = csiphy_rail_at[r] + VRM_VOLTAGE;
			values[n++] = CAMERA.csiphy_supplies[r].mv;
			addresses[n] = csiphy_rail_at[r] + VRM_MODE;
			values[n++] = VRM_MODE_HPM;
			addresses[n] = csiphy_rail_at[r] + VRM_ENABLE;
			values[n++] = 1;
		} else {
			addresses[n] = csiphy_rail_at[r] + VRM_ENABLE;
			values[n++] = 0;
			addresses[n] = csiphy_rail_at[r] + VRM_MODE;
			values[n++] = 0;
			addresses[n] = csiphy_rail_at[r] + VRM_VOLTAGE;
			values[n++] = 0;
		}
	}
	if (n == 0) {
		return true;
	}
	sent = rpmh_write(n, addresses, values);
	say("camera: RPMh %s the CSI receivers' suppl%s (%s at %u mV first)%s\n", sent == RPMH_DONE ? "took" :
	    sent == RPMH_NOT_SENT ? "WAS NOT ASKED FOR" : "DID NOT SAY IT TOOK", count == 1 ? "y" : "ies",
	    CAMERA.csiphy_supplies[0].name, CAMERA.csiphy_supplies[0].mv, on ? ", on" : ", given back");
	return sent == RPMH_DONE;
}

/* ---- PLL0: a Lucid Ole --------------------------------------------------------------------------------- */

/* the registers of a Lucid Ole (clk-alpha-pll.c: CLK_ALPHA_PLL_TYPE_LUCID_OLE); MODE is camera.c's PLL_MODE */
#define OLE_OPMODE              0x04    /* 0 standby, 1 run */
#define OLE_STATE               0x08
#define OLE_STATUS              0x0c
#define OLE_L_VAL               0x10    /* [15:0] L; [23:16] the calibration's L and [31:24] the ring oscillator's: 0x44 each */
#define OLE_ALPHA_VAL           0x14
#define OLE_USER_CTL            0x18    /* [2:0] the outputs on; [13:10] the even output's post-divider, as half of it; [17:14] the odd one's, less one */
#define OLE_USER_CTL_U          0x1c
#define OLE_CONFIG_CTL          0x20
#define OLE_CONFIG_CTL_U        0x24
#define OLE_CONFIG_CTL_U1       0x28
#define OLE_TEST_CTL            0x2c
#define OLE_TEST_CTL_U          0x30
#define OLE_TEST_CTL_U1         0x34
#define OLE_TEST_CTL_U2         0x38
#define OLE_RESET_N             (1u << 2)       /* MODE */
#define OLE_PCAL_NOT_DONE       (1u << 8)       /* MODE: the calibration has not run (LUCID_EVO_PCAL_NOT_DONE) */

/* alpha_pll_lucid_evo_enable(): out of reset, run, locked, the outputs on */
static bool
pll0_ole_run(void)
{
	if (!camcc_any(PLL0 + OLE_OPMODE, 1, 1)) {
		return false;
	}
	if (!wait_bits(PLL0 + PLL_MODE, 1u << 31, 1u << 31, 1000)) {
		say("camera: camcc's PLL0 (a Lucid Ole) does not lock (mode %#x, status %#x)\n", rd(camcc + PLL0 + PLL_MODE),
		    rd(camcc + PLL0 + OLE_STATUS));
		give_up("a PLL that does not lock");
		return false;
	}
	return camcc_any(PLL0 + OLE_USER_CTL, rd(camcc + PLL0 + OLE_USER_CTL) | 7, 7) &&
	       camcc_any(PLL0 + PLL_MODE, rd(camcc + PLL0 + PLL_MODE) | 1, 1);
}

/*
 * clk_lucid_ole_pll_configure(): L with its two calibrations (the calibration's L is the SoC file's second value, or the
 * driver's own 0x44), alpha, the three config words, the user's two, the test words that are not 0 (the SoC file's tenth to
 * twelfth: TEST_CTL's upper, upper 1 and upper 2); the outputs off, standby, out of reset. Then prepare's calibration, once,
 * where the chip says it has not run; then run.
 */
static bool
pll0_ole_up(void)
{
	static const uint32_t at[] = { OLE_ALPHA_VAL, OLE_CONFIG_CTL, OLE_CONFIG_CTL_U, OLE_CONFIG_CTL_U1, OLE_USER_CTL, OLE_USER_CTL_U };
	uint32_t mode = rd(camcc + PLL0 + PLL_MODE);

	if (mode & (1u | 1u << 25 | 1u << 31)) {
		give_up("camcc's PLL0 is running already (somebody else's)");
		return false;
	}
	if (!camcc_any(PLL0 + OLE_L_VAL, CAMERA.pll0_config[0] | (CAMERA.pll0_config[1] ? CAMERA.pll0_config[1] : 0x44u) << 16 |
	    0x44u << 24, ~0u)) {
		return false;
	}
	for (unsigned i = 0; i < 6; i++) {
		if (!camcc_any(PLL0 + at[i], CAMERA.pll0_config[i + 2], ~0u)) {
			return false;
		}
	}
	for (unsigned i = 0; i < 3; i++) {
		if (CAMERA.pll0_config[9 + i] != 0 && !camcc_any(PLL0 + OLE_TEST_CTL_U + 4 * i, CAMERA.pll0_config[9 + i], ~0u)) {
			return false;
		}
	}
	pll_on = true;
	if (!camcc_any(PLL0 + PLL_MODE, mode & ~1u, 1) || !camcc_any(PLL0 + OLE_OPMODE, 0, 1) ||
	    !camcc_any(PLL0 + PLL_MODE, rd(camcc + PLL0 + PLL_MODE) | OLE_RESET_N, OLE_RESET_N)) {
		return false;
	}
	if (rd(camcc + PLL0 + PLL_MODE) & OLE_PCAL_NOT_DONE) {
		if (!pll0_ole_run()) {
			return false;
		}
		wr(camcc + PLL0 + PLL_MODE, rd(camcc + PLL0 + PLL_MODE) & ~1u);
		wr(camcc + PLL0 + OLE_USER_CTL, rd(camcc + PLL0 + OLE_USER_CTL) & ~7u);
		wr(camcc + PLL0 + OLE_OPMODE, 0);
		say("camera: camcc's PLL0 (a Lucid Ole) calibrated (mode %#x)\n", rd(camcc + PLL0 + PLL_MODE));
	}
	if (!pll0_ole_run()) {
		return false;
	}
	say("camera: camcc's PLL0 (a Lucid Ole) locked at %u MHz (mode %#x, user_ctl %#x)\n", pll0_khz() / 1000,
	    rd(camcc + PLL0 + PLL_MODE), rd(camcc + PLL0 + OLE_USER_CTL));
	return true;
}

/* _alpha_pll_lucid_evo_disable(), then into reset as it was found */
static void
pll0_ole_down(void)
{
	wr(camcc + PLL0 + PLL_MODE, rd(camcc + PLL0 + PLL_MODE) & ~1u);
	wr(camcc + PLL0 + OLE_USER_CTL, rd(camcc + PLL0 + OLE_USER_CTL) & ~7u);
	wr(camcc + PLL0 + OLE_OPMODE, 0);
	wr(camcc + PLL0 + PLL_MODE, rd(camcc + PLL0 + PLL_MODE) & ~OLE_RESET_N);
	pll_on = false;
	say("camera: camcc's PLL0 (a Lucid Ole) off (mode %#x)\n", rd(camcc + PLL0 + PLL_MODE));
}

/* ---- CSID-lite: camss-csid-gen3.c ---------------------------------------------------------------------- */

#define G3_HW_VERSION           0x000
#define G3_RST_CFG              0x00c
#define G3_RST_CMD              0x010
#define G3_IRQ_CMD              0x014
#define G3_RUP_AUP_CMD          0x018
#define G3_TOP_IRQ_STATUS       0x07c
#define G3_TOP_IRQ_MASK         0x080
#define G3_TOP_IRQ_CLEAR        0x084
#define G3_BUF_DONE_IRQ_STATUS  0x08c
#define G3_BUF_DONE_IRQ_MASK    0x090
#define G3_BUF_DONE_IRQ_CLEAR   0x094
#define G3_CSI2_RX_IRQ_STATUS   0x09c
#define G3_CSI2_RX_IRQ_MASK     0x0a0
#define G3_CSI2_RX_IRQ_CLEAR    0x0a4
#define G3_RDIN_IRQ_STATUS      0x0ec   /* RDI 0's (0xec + 0x10 rdi) */
#define G3_RDIN_IRQ_CLEAR       0x0f4
#define G3_CSI2_RX_CFG0         0x200
#define G3_CSI2_RX_CFG1         0x204
#define G3_RDI_CFG0             0x500   /* RDI 0's (0x500 + 0x100 rdi) */
#define G3_RDI_CTRL             0x504
#define G3_RDI_CFG1             0x510
#define G3_RDI_OVERFLOW         0x514
#define G3_RDI_IRQ_SUB_PATTERN  0x548
#define G3_RDI_IRQ_SUB_PERIOD   0x54c
#define G3_TOP_RESET_DONE       (1u << 0)
#define G3_BUF_DONE_RDI0        (1u << 1)       /* BUF_DONE_IRQ_STATUS_RDI_OFFSET of a lite CSID that is not a 690's: 1 */
#define G3_RDI_RUP_DONE         (1u << 23)
#define G3_DECODE_PAYLOAD_ONLY  0xfu
#define G3_RUP_AUP_RDI0         0x100010u      /* CSID_RUP_AUP_RDI(0): BIT(4) | BIT(20) */

/* csid_reset(): interrupts cleared and the reset's one masked, then the registers' reset and the hardware's, waited for */
static bool
csid_reset_g3(void)
{
	if (!blk_put(csid, "CSID", G3_TOP_IRQ_CLEAR, 1, false) || !blk_put(csid, "CSID", G3_IRQ_CMD, 1, false) ||
	    !blk_put(csid, "CSID", G3_TOP_IRQ_MASK, 1, true) || !blk_put(csid, "CSID", G3_BUF_DONE_IRQ_CLEAR, G3_BUF_DONE_RDI0, false) ||
	    !blk_put(csid, "CSID", G3_IRQ_CMD, 1, false) || !blk_put(csid, "CSID", G3_BUF_DONE_IRQ_MASK, G3_BUF_DONE_RDI0, true) ||
	    !blk_put(csid, "CSID", G3_RST_CFG, 0x11, true) || !blk_put(csid, "CSID", G3_RST_CMD, 0x5, false)) {
		return false;
	}
	if (!wait_reg(csid, G3_TOP_IRQ_STATUS, G3_TOP_RESET_DONE, G3_TOP_RESET_DONE, 100000)) {
		say("camera: the CSID-lite's reset does not finish (top irq %#x)\n", rd(csid + G3_TOP_IRQ_STATUS));
		give_up("a CSID that does not reset");
		return false;
	}
	blk_put(csid, "CSID", G3_TOP_IRQ_CLEAR, 1, false);
	blk_put(csid, "CSID", G3_IRQ_CMD, 1, false);
	say("camera: CSID-lite 0 reset (version %#x)\n", rd(csid + G3_HW_VERSION));
	return true;
}

/*
 * csid_configure_stream() for RDI 0: the receiver from the sensor's CSIPHY (`phy'), the path for the payload only (RAW10 of
 * vc 0 written as it comes, packed), and the path started. A frame's end is told at the CSID (BUF_DONE_IRQ_MASK above).
 */
static bool
csid_config_g3(int phy, unsigned lanes, uint32_t lane_cfg, uint32_t vc)
{
	uint32_t cfg0 = 1u << 6 | 1u << 8 | G3_DECODE_PAYLOAD_ONLY << 12 | vc << 22 | RAW10_DT << 16;

	if (phy < 0) {
		give_up("a test pattern: Linux's driver of this generation has none for the CSID");
		return false;
	}
	/* __csid_configure_rdi_stream(): dt_id is the port's number, 0 */
	if (!blk_put(csid, "CSID", G3_RDI_CFG0, cfg0, true)) {
		return false;
	}
	/*
	 * RDI_CFG1 as Linux writes it (the payload packed as MIPI has it, a pixel store, the drops and crops enabled). The pixel
	 * store's bit (10) does not stay on this CSID -- written 0x85e0, it reads 0x81e0 (the Alldocube U880, run 478) -- and Linux, which
	 * does not read the register back, goes on all the same: the rest is what is checked.
	 */
	wr(csid + G3_RDI_CFG1, 1u << 15 | 1u << 10 | 1u << 5 | 1u << 6 | 1u << 7 | 1u << 8);
	if ((rd(csid + G3_RDI_CFG1) & ~0x400u) != (1u << 15 | 1u << 5 | 1u << 6 | 1u << 7 | 1u << 8)) {
		say("camera: CSID %#x <- %#x, but it reads %#x\n", G3_RDI_CFG1, 0x85e0u, rd(csid + G3_RDI_CFG1));
		give_up("a camera register that did not read back");
		return false;
	}
	if (
	    !blk_put(csid, "CSID", G3_RDI_IRQ_SUB_PERIOD, 0, true) || !blk_put(csid, "CSID", G3_RDI_IRQ_SUB_PATTERN, 1, true) ||
	    !blk_put(csid, "CSID", G3_RDI_CTRL, 0, false) || !blk_put(csid, "CSID", G3_RDI_CFG0, cfg0 | 1u << 31, true)) {
		return false;
	}
	csid_running = true;
	/* __csid_configure_rx(): the lanes and which of them is which, the CSIPHY (its number and one: CSI2_RX_CFG0_PHY_SEL_BASE_IDX) */
	if (!blk_put(csid, "CSID", G3_CSI2_RX_CFG0, (lanes - 1) | lane_cfg << 4 | (uint32_t)(phy + 1) << 20, true) ||
	    !blk_put(csid, "CSID", G3_CSI2_RX_CFG1, 1u, true)) {      /* ECC_CORRECTION_EN */
		return false;
	}
	return true;
}

/*
 * __csid_ctrl_rdi(): the path started (the command's register reads 0 again). It is started after the write master is armed
 * and its registers' update asked for, as both references do it (Linux: the VFE's stream is enabled before the CSID's is
 * configured; the K90 port: PATH_CONTROL is its last write before the sensor streams) -- csid_start(), after ife_config().
 */
static bool
csid_start_g3(void)
{
	return blk_put(csid, "CSID", G3_RDI_CTRL, 1, false);
}


/* what the ISR clears of a frame: the end (BUF_DONE) and the register update's done */
static void
csid_frame_clear_g3(void)
{
	wr(csid + G3_BUF_DONE_IRQ_CLEAR, G3_BUF_DONE_RDI0);
	wr(csid + G3_IRQ_CMD, 1);
	if (rd(csid + G3_RDIN_IRQ_STATUS) & G3_RDI_RUP_DONE) {
		wr(csid + G3_RDIN_IRQ_CLEAR, G3_RDI_RUP_DONE);
		wr(csid + G3_IRQ_CMD, 1);
	}
}

/* csid_configure_stream(csid, false): the path's command register 0 and its enable off; the receiver's configuration 0 */
static void
csid_down_g3(void)
{
	wr(csid + G3_RDI_CTRL, 0);
	wr(csid + G3_RDI_CFG0, rd(csid + G3_RDI_CFG0) & ~(1u << 31));
	wr(csid + G3_CSI2_RX_CFG0, 0);
}

/* ---- VFE-lite: camss-vfe-gen3.c ------------------------------------------------------------------------ */

/*
 * The bus of a lite VFE (BUS_REG_BASE_780: 0x200) and its write masters, each a client of the bus with its registers
 * from 0x200 on, 0x100 apart (VFE_BUS_WM_*(n) = the bus + 0x200 + n * 0x100): RDI 0's is the client 0, as Linux's driver
 * of the 8650 generation has it. (The K90 port's native path gives RDI 0 the client 0x13 on its own IFE-lite, a 2.5.0; on
 * the Alldocube U880's, a 2.3.1, 0x13 and 0x17 read 0 and keep nothing: run 483.)
 */
#define G3_BUS_BASE             0x200
#define G3_BUS_CGC_OVERRIDE     0x208
#define G3_BUS_TEST_BUS_CTRL    0x2dc
#define G3_BUS_IRQ_STATUS0      0x228
#define G3_BUS_IRQ_STATUS1      0x22c
#define G3_BUS_OVERFLOW_CLEAR   0x260
#define G3_BUS_CCIF_STATUS      0x264
#define G3_BUS_OVERFLOW_STATUS  0x268
#define G3_BUS_SIZE_VIOLATION   0x270
#define G3_WM_CFG               0x00
#define G3_WM_IMAGE_ADDR        0x04    /* in units of 256 bytes, as the frame increment is */
#define G3_WM_FRAME_INCR        0x08
#define G3_WM_IMAGE_CFG_0       0x0c    /* the width's default: 0xffff */
#define G3_WM_IMAGE_CFG_1       0x10
#define G3_WM_IMAGE_CFG_2       0x14    /* the stride's default: 0xffff */
#define G3_WM_PACKER_CFG        0x18
#define G3_WM_HEADER            0x28
#define G3_WM_LINE_DONE         0x2c
#define G3_WM_IRQ_SUB_PERIOD    0x30
#define G3_WM_IRQ_SUB_PATTERN   0x34
#define G3_WM_FRAMEDROP_PERIOD  0x38
#define G3_WM_FRAMEDROP_PATTERN 0x3c
#define G3_WM_MMU_PREFETCH_CFG  0x60
#define G3_WM_MMU_PREFETCH_MAX  0x64
#define G3_WM_ADDR_CONFIG       0x70
#define G3_WM_DEBUG_CFG         0x7c    /* the K90 port writes 0xb00: a constraint error shown in the debug status 1 */
#define G3_WM_DEBUG_STATUS_0    0x80
#define G3_WM_DEBUG_STATUS_1    0x84
#define G3_WM_CONSUMED_ADDR     0x90
#define G3_WM_CONSUMED_ADDR_2   0x94
#define G3_WM_FIFO_COUNT        0x98
#define G3_WM_FIFO_COUNT_2      0x9c
#define G3_WM_CFG_EN            (1u << 0)
#define G3_WM_CFG_MODE          (1u << 16)
#define G3_WM_CGC_OVERRIDE_ALL  0x7ffffff


#define G3_WM_AT(client, reg)   (G3_BUS_BASE + 0x200u + (client) * 0x100u + (reg))
#define G3_WM(reg)              G3_WM_AT(0, reg)

/*
 * vfe_wm_start() for RDI 0 in frame mode, as Linux writes it: no clock gating at the bus's input, a frame's increment in
 * units of 256 bytes, the width and the stride at their defaults, no frame dropped, one interrupt a frame, the prefetch
 * of the pages on, the address of the first frame, a write master on. Nothing is reset first: vfe_global_reset() of this
 * generation writes no register. And nothing is read back, as Linux reads nothing here (the framedrop's pattern reads 0:
 * read 0: the Alldocube U880, run 479); what the registers are is said by show_bus_g3().
 *
 * (2026-12-12, the Alldocube U880, runs 478 to 490) With these rows alone the write master took the CSID's frames and wrote
 * nothing: two of its clocks were off -- camcc's qdss_debug_xo (cam_cc_qdss_debug_xo_clk, in Linux's clock list for every
 * VFE) and the CAMNOC's other bus clock (cam_cc_camnoc_axi_nrt_clk: Linux gives a lite VFE the RT one only) --, and each
 * alone was not enough. The camera's branches in clocks_up() have both since runs 488 and 490.
 */
static void
wm_arm_g3(unsigned client, uint64_t address, uint32_t frame_inc)
{
	static const struct { uint32_t at, value; } rows[] = {
		{ G3_WM_FRAME_INCR, 0 },                 /* the frame's increment, in units of 256 bytes: below */
		{ G3_WM_IMAGE_CFG_0, 0xffff },           /* the width's default */
		{ G3_WM_IMAGE_CFG_2, 0xffff },           /* the stride's default */
		{ G3_WM_PACKER_CFG, 0 },
		{ G3_WM_FRAMEDROP_PERIOD, 0 },
		{ G3_WM_FRAMEDROP_PATTERN, 1 },          /* no frame dropped */
		{ G3_WM_IRQ_SUB_PERIOD, 0 },
		{ G3_WM_IRQ_SUB_PATTERN, 1 },            /* one interrupt a frame */
		{ G3_WM_MMU_PREFETCH_CFG, 1 },
		{ G3_WM_MMU_PREFETCH_MAX, 0xffffffffu },
		{ G3_WM_IMAGE_ADDR, 0 },                 /* the first frame's address: below, in units of 256 bytes */
		{ G3_WM_CFG, G3_WM_CFG_EN | G3_WM_CFG_MODE },
	};

	blk_put(ife, "IFE", G3_BUS_CGC_OVERRIDE, G3_WM_CGC_OVERRIDE_ALL, false);
	blk_put(ife, "IFE", G3_BUS_TEST_BUS_CTRL, 0, false);
	for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		uint32_t value = rows[i].value;

		if (rows[i].at == G3_WM_FRAME_INCR) {
			value = frame_inc >> 8;
		} else if (rows[i].at == G3_WM_IMAGE_ADDR) {
			value = (uint32_t)(address >> 8);
		}
		blk_put(ife, "IFE", G3_WM_AT(client, rows[i].at), value, false);
	}
}

/*
 * (2026-12-12, the Alldocube U880, runs 486 to 494) The write master's address and its increment count 256 bytes, and what is not a
 * multiple of that is cut down to it without a word: 0x403ee780 was asked for a second frame and it began at 0x403ee700. A place
 * and an increment are whole multiples of 256 bytes or nothing is written for them (camera.c: CAM_FRAME_PLACE).
 */
static bool
ife_config_g3(uint64_t address, uint32_t frame_inc)
{
	if (((address | frame_inc) & 0xffu) != 0) {
		say("camera: the write master's address (%#llx) and frame increment (%#x) are in units of 256 bytes\n", address,
		    frame_inc);
		give_up("a frame's place the write master cannot address");
		return false;
	}
	wm_arm_g3(0, address, frame_inc);
	ife_running = true;
	say("camera: IFE-lite 0 (version %#x): write master 0 (the bus's client 0) to %#llx, %u bytes a frame on (reads back: cfg %#x, "
	    "address %#x, increment %#x)\n", rd(ife + IFE_HW_VERSION), address, frame_inc, rd(ife + G3_WM(G3_WM_CFG)),
	    rd(ife + G3_WM(G3_WM_IMAGE_ADDR)), rd(ife + G3_WM(G3_WM_FRAME_INCR)));
	/*
	 * The registers updated (vfe_wm_update() and camss_reg_update() after vfe_wm_start()): the write master's configuration and
	 * its address are shadowed until the update, which takes them at the next start of frame -- without it the CSID's path
	 * saw the frame's start and end and nothing was written (the Alldocube U880, run 480).
	 */
	wr(csid + G3_RUP_AUP_CMD, G3_RUP_AUP_RDI0);
	return true;
}

/* vfe_wm_update() and camss_reg_update(): the next frame's address (in units of 256 bytes), taken by the register update at
 * the next start of frame */
static void
ife_next_address_g3(uint64_t address)
{
	if ((address & 0xffu) != 0) {
		/* (the master's own increment would carry the frames on from where it is: out, that nothing more is written) */
		say("camera: the write master's next address (%#llx) is not in units of 256 bytes: the write master out\n", address);
		give_up("a frame's place the write master cannot address");
		wr(ife + G3_WM(G3_WM_CFG), 0);
		return;
	}
	blk_put(ife, "IFE", G3_WM(G3_WM_IMAGE_ADDR), (uint32_t)(address >> 8), false);
	wr(csid + G3_RUP_AUP_CMD, G3_RUP_AUP_RDI0);
}

/* vfe_wm_stop(): the write master off; and the registers updated that it is */
static void
ife_down_g3(void)
{
	wr(ife + G3_WM(G3_WM_CFG), 0);
	wr(csid + G3_RUP_AUP_CMD, G3_RUP_AUP_RDI0);
	spin_us(1000);
}

/* What the bus holds and its write master 0 (the K90 port's cam_diag_capture_failure() reads these) */
static void
show_bus_g3(const char *when)
{
	say("camera: the bus %s: irq %#x %#x, ccif %#x, overflow %#x, size violation %#x; the write master 0: cfg %#x, address %#x, "
	    "increment %#x, image %#x %#x %#x, packer %#x, framedrop %#x/%#x, irq %#x/%#x, prefetch %#x %#x, debug cfg %#x\n", when,
	    rd(ife + G3_BUS_IRQ_STATUS0), rd(ife + G3_BUS_IRQ_STATUS1), rd(ife + G3_BUS_CCIF_STATUS), rd(ife + G3_BUS_OVERFLOW_STATUS),
	    rd(ife + G3_BUS_SIZE_VIOLATION), rd(ife + G3_WM_AT(0, G3_WM_CFG)), rd(ife + G3_WM_AT(0, G3_WM_IMAGE_ADDR)),
	    rd(ife + G3_WM_AT(0, G3_WM_FRAME_INCR)), rd(ife + G3_WM_AT(0, G3_WM_IMAGE_CFG_0)), rd(ife + G3_WM_AT(0, G3_WM_IMAGE_CFG_1)),
	    rd(ife + G3_WM_AT(0, G3_WM_IMAGE_CFG_2)), rd(ife + G3_WM_AT(0, G3_WM_PACKER_CFG)),
	    rd(ife + G3_WM_AT(0, G3_WM_FRAMEDROP_PERIOD)), rd(ife + G3_WM_AT(0, G3_WM_FRAMEDROP_PATTERN)),
	    rd(ife + G3_WM_AT(0, G3_WM_IRQ_SUB_PERIOD)), rd(ife + G3_WM_AT(0, G3_WM_IRQ_SUB_PATTERN)),
	    rd(ife + G3_WM_AT(0, G3_WM_MMU_PREFETCH_CFG)), rd(ife + G3_WM_AT(0, G3_WM_MMU_PREFETCH_MAX)),
	    rd(ife + G3_WM_AT(0, G3_WM_DEBUG_CFG)));
	say("camera:   the write master 0: debug %#x %#x, consumed %#x %#x, fifo %#x %#x\n",
	    rd(ife + G3_WM_AT(0, G3_WM_DEBUG_STATUS_0)), rd(ife + G3_WM_AT(0, G3_WM_DEBUG_STATUS_1)),
	    rd(ife + G3_WM_AT(0, G3_WM_CONSUMED_ADDR)), rd(ife + G3_WM_AT(0, G3_WM_CONSUMED_ADDR_2)),
	    rd(ife + G3_WM_AT(0, G3_WM_FIFO_COUNT)), rd(ife + G3_WM_AT(0, G3_WM_FIFO_COUNT_2)));
}

/* (EXPERIMENT 2026-12-12) the RCGs' and the branches' registers as clocks_up() has left them */
static void
show_clocks_g3(void)
{
	for (unsigned i = 0; i < sizeof(rcgs) / sizeof(rcgs[0]); i++) {
		say("camera:   the RCG %s: cmd %#x, cfg %#x\n", rcgs[i].name, rd(camcc + rcgs[i].cmd), rd(camcc + rcgs[i].cmd + 4));
	}
	for (unsigned i = 0; i < sizeof(branches) / sizeof(branches[0]); i++) {
		vm_offset_t base = branches[i].gcc ? gcc : camcc;

		say("camera:   the branch %s: %#x\n", branches[i].name, branches[i].cbcr != 0 ? rd(base + branches[i].cbcr) : 0);
	}
}

/* ---- CSIPHY: the 2-phase D-PHY of GEN2 2.2.0 ----------------------------------------------------------- */

#define G3_PHY_CMN              0x1000  /* CSIPHY_3PH_CMN_CSI_COMMON_CTRLn(offset, n): 0x1000 + 4 n */
#define G3_PHY_CTRL(n)          (G3_PHY_CMN + 4u * (n))
#define G3_PHY_STATUS(n)        (G3_PHY_CMN + 0xb0u + 4u * (n))
#define G3_PHY_CTRL5_CLK_ENABLE (1u << 7)
#define G3_PHY_CTRL6_PWRDN_B    (1u << 0)
#define G3_PHY_CTRL6_SHOW_REV   (1u << 1)

/* a row of csiphy_lane_regs: the register, its value, whether the row's value is the settle count's, the wait after it */
struct phy_row {
	uint16_t        at;
	uint8_t         value;
	uint8_t         settle;
	uint8_t         delay_us;
};

/* lane_regs_sm8650: the clock lane's block (at 0x0e00), then a data lane's (at 0x0000, 0x0400, 0x0800 and 0x0c00) */
static const struct phy_row phy_clock_8650[] = {
	{ 0x0e94, 0x00, 0, 0 }, { 0x0ea0, 0x00, 0, 0 }, { 0x0e90, 0x0f, 0, 0 }, { 0x0e98, 0x08, 0, 0 },
	{ 0x0e94, 0x07, 0, 0xd1 }, { 0x0e30, 0x00, 0, 0 }, { 0x0e28, 0x04, 0, 0 }, { 0x0e00, 0x80, 0, 0 },
	{ 0x0e0c, 0xff, 0, 0 }, { 0x0e38, 0x1f, 0, 0 }, { 0x0e2c, 0x01, 0, 0 }, { 0x0e34, 0x0f, 0, 0 },
	{ 0x0e1c, 0x0a, 0, 0 }, { 0x0e14, 0x60, 0, 0 }, { 0x0e3c, 0xb8, 0, 0 }, { 0x0e04, 0x0c, 0, 0 },
	{ 0x0e20, 0x00, 0, 0 }, { 0x0e08, 0x00, 1, 0 }, { 0x0e10, 0x52, 0, 0 },
};
static const struct phy_row phy_data_8650[] = {
	{ 0x0094, 0x00, 0, 0 }, { 0x00a0, 0x00, 0, 0 }, { 0x0090, 0x0f, 0, 0 }, { 0x0098, 0x08, 0, 0 },
	{ 0x0094, 0x07, 0, 0x01 }, { 0x0030, 0x00, 0, 0 }, { 0x0000, 0x8e, 0, 0 }, { 0x0038, 0xfe, 0, 0 },
	{ 0x002c, 0x01, 0, 0 }, { 0x0034, 0x0f, 0, 0 }, { 0x001c, 0x0a, 0, 0 }, { 0x0014, 0x60, 0, 0 },
	{ 0x003c, 0xb8, 0, 0 }, { 0x0004, 0x0c, 0, 0 }, { 0x0020, 0x00, 0, 0 }, { 0x0008, 0x00, 1, 0 },
	{ 0x0010, 0x52, 0, 0 },
};
static const uint32_t phy_data_bases_8650[4] = { 0x0000, 0x0400, 0x0800, 0x0c00 };

/*
 * csiphy_gen2_config_lanes(): each row written (the settle count where the row says so), then waited for as the row says. Linux
 * does not read the rows back, and the D-PHY's registers have bits of their own that do not read as they were written: what
 * differs is said (the first few), and the lanes go on all the same.
 */
static bool
phy_rows_g3(const struct phy_row *rows, unsigned count, uint32_t base, unsigned settle)
{
	unsigned differ = 0;

	for (unsigned i = 0; i < count; i++) {
		uint32_t value = rows[i].settle ? (uint8_t)settle : rows[i].value;

		blk_put(csiphy, "CSIPHY", base + rows[i].at, value, false);
		if (rows[i].delay_us != 0) {
			spin_us(rows[i].delay_us);
		}
	}
	for (unsigned i = 0; i < count; i++) {
		uint32_t value = rows[i].settle ? (uint8_t)settle : rows[i].value, now = rd(csiphy + base + rows[i].at);

		if (now != value && differ++ < 4) {
			say("camera: CSIPHY %#x <- %#x reads %#x (a bit of its own, taken as it reads)\n", base + rows[i].at, value, now);
		}
	}
	if (differ > 4) {
		say("camera: CSIPHY: %u registers more read otherwise than they were written\n", differ - 4);
	}
	return true;
}
/*
 * csiphy_settle_cnt_calc(): t_hs_settle the most a transmitter takes to prepare (85 ns and six unit intervals), less six timer
 * clocks, in timer clocks -- the timer clock at 400 MHz (csiphyN_timer, csiphy_res_sm8650): 2.5 ns a clock. The unit interval
 * is a second of the link frequency halved, and the link frequency is half the bit rate: so a second of the bit rate (893 ps at
 * 1120 Mbit/s: 30).
 */
static unsigned
phy_settle_8650(uint64_t bits_per_lane)
{
	uint64_t ui_ps = 1000000000000ull / bits_per_lane;

	return (unsigned)((85000u + 6u * ui_ps) / 2500u) - 6u;
}

/* csiphy_reset(), csiphy_hw_version_read(), csiphy_lanes_enable() and the interrupt masks off */
static bool
csiphy_up_g3(unsigned lanes, uint32_t lane_assign, unsigned settle, uint64_t bits_per_lane)
{
	uint32_t lane_enable = G3_PHY_CTRL5_CLK_ENABLE, version;

	/* csiphy_get_lane_mask(): a D-PHY data lane n at bit 2n, the clock lane's at 7 */
	for (unsigned l = 0; l < lanes; l++, lane_assign >>= 4) {
		unsigned n = lane_assign & 0xf;

		if (n > 3) {
			give_up("a lane assignment not known here");
			return false;
		}
		lane_enable |= 1u << (2 * n);
	}
	if (settle == 0) {
		settle = phy_settle_8650(bits_per_lane);
	}
	if (!csiphy_rails(true)) {
		return false;
	}
	wr(csiphy + G3_PHY_CTRL(0), 1);
	spin_us(5000);
	wr(csiphy + G3_PHY_CTRL(0), 0);
	csiphy_running = true;
	wr(csiphy + G3_PHY_CTRL(6), G3_PHY_CTRL6_SHOW_REV);
	version = rd(csiphy + G3_PHY_STATUS(12)) | rd(csiphy + G3_PHY_STATUS(13)) << 8 | rd(csiphy + G3_PHY_STATUS(14)) << 16 |
	    rd(csiphy + G3_PHY_STATUS(15)) << 24;
	wr(csiphy + G3_PHY_CTRL(5), lane_enable);
	wr(csiphy + G3_PHY_CTRL(6), G3_PHY_CTRL6_PWRDN_B);
	wr(csiphy + G3_PHY_CTRL(7), 0x02);
	wr(csiphy + G3_PHY_CTRL(0), 0x00);
	if (!phy_rows_g3(phy_clock_8650, sizeof(phy_clock_8650) / sizeof(phy_clock_8650[0]), 0, settle)) {
		return false;
	}
	for (unsigned l = 0; l < 4; l++) {
		if (!phy_rows_g3(phy_data_8650, sizeof(phy_data_8650) / sizeof(phy_data_8650[0]), phy_data_bases_8650[l], settle)) {
			return false;
		}
	}
	for (unsigned i = 11; i < 22; i++) {
		wr(csiphy + G3_PHY_CTRL(i), 0);
	}
	say("camera: CSIPHY %u configured (version %#x): %u lane(s), D-PHY, lanes enabled %#x, settle count %u for %llu bit/s a lane\n",
	    hw->csiphy, version, lanes, lane_enable, settle, bits_per_lane);
	return true;
}

static void
show_csiphy_g3(const char *when)
{
	char line[200];
	int at = snprintf(line, sizeof(line), "camera: CSIPHY %u %s, status:", hw->csiphy, when);

	for (unsigned i = 0; i < 11 && at < (int)sizeof(line) - 6; i++) {
		at += snprintf(line + at, sizeof(line) - (size_t)at, " %02x", rd(csiphy + G3_PHY_STATUS(i)) & 0xff);
	}
	say("%s\n", line);
}

/* csiphy_lanes_disable(); and the receivers' supplies given back */
static void
csiphy_down_g3(void)
{
	wr(csiphy + G3_PHY_CTRL(5), 0);
	wr(csiphy + G3_PHY_CTRL(6), 0);
	csiphy_running = false;
	(void)csiphy_rails(false);
}

static void
show_paths_g3(const char *when)
{
	uint32_t rdi = rd(csid + G3_RDIN_IRQ_STATUS);

	say("camera: %s: CSID top irq %#x, rx irq %#x, frames done %#x, RDI0 irq %#x; RDI0 cfg %#x %#x ctrl %#x, rx cfg %#x %#x; "
	    "IFE version %#x, WM cfg %#x, image address %#x, frame increment %#x\n", when, rd(csid + G3_TOP_IRQ_STATUS),
	    rd(csid + G3_CSI2_RX_IRQ_STATUS), rd(csid + G3_BUF_DONE_IRQ_STATUS), rdi, rd(csid + G3_RDI_CFG0), rd(csid + G3_RDI_CFG1),
	    rd(csid + G3_RDI_CTRL), rd(csid + G3_CSI2_RX_CFG0), rd(csid + G3_CSI2_RX_CFG1), rd(ife + IFE_HW_VERSION),
	    rd(ife + G3_WM(G3_WM_CFG)), rd(ife + G3_WM(G3_WM_IMAGE_ADDR)), rd(ife + G3_WM(G3_WM_FRAME_INCR)));
	/* the path's bits as camss-csid-680.c names them: what came to the path's input, what it dropped, what went wrong */
	say("camera:   RDI0 irq: input SOF %u, SOL %u, EOL %u, EOF %u; dropped SOF %u, SOL %u, EOL %u, EOF %u; CAMIF SOF %u, EOF %u; "
	    "FIFO overflow %u; pixel count error %u, line count error %u; frame dropped in error %u, error recovery overflow %u; "
	    "register update done %u; CCIF violation %u; bits 30 and 31: %u %u\n", (rdi >> 12) & 1, (rdi >> 11) & 1, (rdi >> 10) & 1,
	    (rdi >> 9) & 1, (rdi >> 8) & 1, (rdi >> 7) & 1, (rdi >> 6) & 1, (rdi >> 5) & 1, (rdi >> 4) & 1, (rdi >> 3) & 1,
	    (rdi >> 2) & 1, (rdi >> 13) & 1, (rdi >> 14) & 1, (rdi >> 18) & 1, (rdi >> 19) & 1, (rdi >> 23) & 1, (rdi >> 29) & 1,
	    (rdi >> 30) & 1, (rdi >> 31) & 1);
}

#endif /* HAKIOS_CAMERA_8650_H */
