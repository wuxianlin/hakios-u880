/*
 * Internal definitions for the Alldocube U880's video decoder: Qualcomm's Iris, VPU 3.3 (video-codec@aa00000,
 * videocc@aaf0000, apps-smmu@15000000 SID 0x1940/0x1947, PAS 9 video_region@9899c000, HFI Gen2).
 *
 * The protocol and the session engine (iris_hfi.c) are the reference port's, where the decoder was seen working on a
 * VPU 3.5; what is the tablet's own is here: the firmware's name, how many pipes the core has, the clock controller's
 * registers (another generation's) and, in iris_hw.c, the order Linux brings this SoC's decoder up in.
 */
#ifndef _BSD_DEV_HAKIOS_IRIS_PRIVATE_H_
#define _BSD_DEV_HAKIOS_IRIS_PRIVATE_H_

#include "iris_ioctl.h"

/* The buffers' identities, said when a reply is refused or a message carries an error (iris_buffers.inc): on -- it
 * speaks only then, and the runs want it (run 371's refused reply said nothing of its buffer). */
#ifndef HAKIOS_IRIS_BUFFER_DIAGNOSTICS
#define HAKIOS_IRIS_BUFFER_DIAGNOSTICS 1
#endif

#ifndef HAKIOS_IRIS_HOST_TEST
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include "board.h"              /* the SoC file's iris { }, clocks { }, smmu { }, rpmh { }: where the blocks are */
#include "log.h"
#include "scm.h"                /* TrustZone's calls, one at a time where board.c has the gate */
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/vnode.h>
#include <vm/memory_types.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>     /* xnu-12377: the KMA flags and kmem_alloc moved here */

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern vm_offset_t ml_io_map_wcomb(vm_offset_t phys_addr, vm_size_t size);
extern vm_offset_t ml_io_map_unmappable(vm_offset_t phys_addr, vm_size_t size, unsigned int flags);
extern void ml_io_unmap(vm_offset_t addr, vm_size_t sz);
extern uint64_t kvtophys(vm_offset_t va);
extern const uint8_t *hakios_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);
#endif /* !HAKIOS_IRIS_HOST_TEST */

#ifdef HAKIOS_IRIS_HOST_TEST
#define iris_say(...) printf("iris: " __VA_ARGS__)
#else
#define iris_say(...) hakios_say("iris: " __VA_ARGS__)
#endif

/* the tablet's decoder: the image the stock kernel names for this SoC (Linux's sm7675_data: "qcom/vpu/vpu30_2v.mbn"; it is
 * signed for the SoC and is in no public firmware package), and the core's two pipes (its num_vpp_pipe: the reference
 * port's VPU 3.5 has four, and sizes its buffers for them) */
#define IRIS_FIRMWARE                  "vpu30_2v.mbn"
#define IRIS_VPP_PIPES                 2u

/* where the blocks are: the SoC file's (iris { }, clocks { }, smmu { }, rpmh { } -- board.h), not one tablet's numbers;
 * the windows' sizes are the blocks' own */
#define IRIS_GCC_PHYS                   ((uint64_t)hakios_board()->clocks.gcc)
#define IRIS_GCC_SIZE                   0x000b0000UL
#define IRIS_VIDCC_PHYS                 ((uint64_t)hakios_board()->iris.video_cc)
#define IRIS_VIDCC_SIZE                 0x00010000UL
#define IRIS_MMIO_PHYS                  ((uint64_t)hakios_board()->iris.mmio)
#define IRIS_MMIO_SIZE                  0x000f0000UL
#define IRIS_APPS_SMMU_PHYS             ((uint64_t)hakios_board()->smmu.apps)
#define IRIS_APPS_SMMU_SIZE             0x00100000UL
#define IRIS_VIDEO_MEM_PHYS             ((uint64_t)hakios_board()->iris.video_mem)
#define IRIS_VIDEO_MEM_SIZE             (hakios_board()->iris.video_mem_size)
#define IRIS_PAS_ID                     9u

/* GCC video branches (gcc-cliffs.c: gcc_video_ahb_clk, gcc_video_axi0_clk, gcc_video_xo_clk) */
#define GCC_VIDEO_AHB_CBCR              0x32004u    /* the tablet's mainline port switches this one and the crystal's on in its own probe: "videocc registers sit behind these two gates" */
#define GCC_VIDEO_AXI0_CBCR             0x32018u    /* the decoder's "iface" clock; BRANCH_HALT_SKIP */
#define GCC_VIDEO_XO_CBCR               0x32030u
#define CBCR_ENABLE                     (1u << 0)
#define CBCR_OFF                        (1u << 31)
#define CBCR_FSM                       (0x7u << 28)      /* the interconnect's own word of the branch (NOC_FSM_STATUS) */
#define CBCR_FSM_ON                     (0x2u << 28)

/*
 * VIDEO_CC, the video clock controller at 0xaaf0000: as Linux's videocc-sm8550.c has it for "qcom,sm8650-videocc" -- what
 * the tablet's own tree names the block --, its power domains as gdsc.c handles them, PLL0 as clk-alpha-pll.c's Lucid OLE
 * (clk_alpha_pll_regs[CLK_ALPHA_PLL_TYPE_LUCID_OLE]; its operations are the Lucid EVO's) and the core clock's source as
 * clk-rcg2.c's. (The reference port's tablet has another generation of this block: none of its numbers is here.)
 */
#define VIDCC_PLL0_MODE                 0x0000u    /* PLL_MODE */
#define VIDCC_PLL0_OPMODE               0x0004u
#define VIDCC_PLL0_L_VAL                0x0010u    /* [15:0] L, [23:16] CAL_L, [31:24] RINGOSC_CAL_L */
#define VIDCC_PLL0_ALPHA_VAL            0x0014u
#define VIDCC_PLL0_USER_CTL             0x0018u
#define VIDCC_PLL0_USER_CTL_U           0x001cu
#define VIDCC_PLL0_CONFIG_CTL           0x0020u
#define VIDCC_PLL0_CONFIG_CTL_U         0x0024u
#define VIDCC_PLL0_CONFIG_CTL_U1        0x0028u
#define VIDCC_PLL0_TEST_CTL             0x002cu
#define VIDCC_PLL0_TEST_CTL_U           0x0030u
#define VIDCC_PLL0_TEST_CTL_U1          0x0034u
#define VIDCC_PLL0_TEST_CTL_U2          0x0038u
#define VIDCC_MVS0_CMD_RCGR             0x8000u    /* video_cc_mvs0_clk_src: PLL0, divided by one */
#define VIDCC_MVS0_CFG_RCGR             0x8004u
#define VIDCC_MVS0C_DIV2_CDIVR          0x8070u    /* video_cc_mvs0c_div2_div_clk_src: fixed by the hardware, read only */
#define VIDCC_MVS0_DIV_CDIVR            0x80c4u    /* video_cc_mvs0_div_clk_src: the same */
#define VIDCC_AHB_CMD_RCGR              0x8030u    /* video_cc_ahb_clk_src, as the stock's own driver has it */
#define VIDCC_AHB_CFG_RCGR              0x8034u
#define VIDCC_XO_CMD_RCGR               0x810cu
#define VIDCC_XO_CFG_RCGR               0x8110u
#define VIDCC_SLEEP_CMD_RCGR            0x80e0u    /* video_cc_sleep_clk_src */
#define VIDCC_MVS0C_CBCR                0x8064u    /* video_cc_mvs0c_clk: the decoder's "core" clock */
#define VIDCC_MVS0_CBCR                 0x80b8u    /* video_cc_mvs0_clk: "vcodec0_core" */
#define VIDCC_AHB_CBCR                  0x80f4u    /* the three the driver switches on at its probe (video_cc_sm8650_critical_cbcrs) */
#define VIDCC_XO_CBCR                   0x8124u
#define VIDCC_SLEEP_CBCR                0x8150u
#define VIDCC_MVS0_SHIFT_CBCR           0x8128u    /* the crystal's clocks of the two domains' shift logic: nothing asks for them */
#define VIDCC_MVS0C_SHIFT_CBCR          0x812cu
#define VIDCC_MVS0C_GDSCR               0x804cu    /* the controller's domain ("venus") */
#define VIDCC_MVS0_GDSCR                0x80a4u    /* the core's ("vcodec0"); it can be left to the hardware's own trigger */
#define VIDCC_CFG_GDSCR_OFFSET          0x0004u
/* GDSCR: [0] SW_COLLAPSE, [1] HW_CONTROL, [2] SW_OVERRIDE, [11] RETAIN_FF_ENABLE, [15:12] CLK_DIS_WAIT, [19:16] EN_FEW_WAIT,
 * [23:20] EN_REST_WAIT; CFG_GDSCR: [15] POWER_DOWN_COMPLETE, [16] POWER_UP_COMPLETE (gdsc.c; run 364 read both domains off
 * as GDSCR 0x226801 and CFG 0x4088000). Both wait 2, 2 and 6 cycles (en_rest_wait_val, en_few_wait_val, clk_dis_wait_val
 * of video_cc_mvs0c_gdsc and video_cc_mvs0_gdsc). */
#define GDSC_SW_COLLAPSE                (1u << 0)
#define GDSC_HW_CONTROL                 (1u << 1)
#define GDSC_SW_OVERRIDE                (1u << 2)
#define GDSC_TIMERS_MASK                (0xfu << 12 | 0xfu << 16 | 0xfu << 20)
#define GDSC_TIMERS                     (0x2u << 20 | 0x2u << 16 | 0x6u << 12)
#define GDSC_POWER_DOWN_COMPLETE        (1u << 15)
#define GDSC_POWER_UP_COMPLETE          (1u << 16)
#define GDSC_RETAIN_FF_ENABLE           (1u << 11)
/* the three resets of the decoder's node (reset-names "bus", "xo", "core": sm8650_clk_reset_table): a bit of a branch's
 * own register (reset-qcom.c: assert, wait, deassert) */
#define GCC_VIDEO_AXI0_ARES             GCC_VIDEO_AXI0_CBCR   /* { 0x32018, bit 2 } */
#define VIDCC_XO_ARES                   VIDCC_XO_CBCR         /* { 0x8124, bit 2 }, 100 us */
#define VIDCC_MVS0C_ARES                VIDCC_MVS0C_CBCR      /* { 0x8064, bit 2 }, 1000 us */
#define ARES_BIT                        2u

/*
 * PLL0's configuration for "qcom,sm8650-videocc" (video_cc_pll0_config as video_cc_sm8550_probe() changes it, and
 * clk_lucid_ole_pll_configure(): L and the calibration in one register; a value of zero is not written).
 */
#define VIDCC_PLL0_CAL                  0x44u
#define VIDCC_PLL0_CONFIG_CTL_VAL       0x20485699u
#define VIDCC_PLL0_CONFIG_CTL_U_VAL     0x00182261u
#define VIDCC_PLL0_CONFIG_CTL_U1_VAL    0x82aa299cu
#define VIDCC_PLL0_TEST_CTL_U_VAL       0x00000003u
#define VIDCC_PLL0_TEST_CTL_U1_VAL      0x00009000u
#define VIDCC_PLL0_TEST_CTL_U2_VAL      0x00000034u
#define VIDCC_PLL0_USER_CTL_U_VAL       0x00000005u
#define PLL_OUTCTRL                     (1u << 0)
#define PLL_RESET_N                     (1u << 2)
#define PLL_PCAL_NOT_DONE               (1u << 8)
#define PLL_ACK_LATCH                   (1u << 13)
#define PLL_LATCH_INPUT                 (1u << 14)
#define PLL_UPDATE                      (1u << 22)
#define PLL_LOCK_DET                    (1u << 31)
#define PLL_RUN                         1u
#define PLL_OUT_MASK                    0x7u
/* the operating points the decoder's node lists (opp-hz of video-codec@aa00000 for "vcodec0_core") and what PLL0 is set
 * to for each (ftbl_video_cc_mvs0_clk_src_sm8650: the core's clock is a third of the source's): the highest is what Linux
 * runs the decoder at (iris_enable_power_domains(): the recommended operating point of ULONG_MAX). 1600 MHz is 83 and a
 * third of the crystal's 19.2 (__alpha_pll_trion_set_rate(): alpha rounded up). */
#define VIDCC_PLL0_XO_HZ                19200000u
#define IRIS_PLL0_L                     0x53u
#define IRIS_PLL0_ALPHA                 0x5556u

/*
 * the decoder's registers, as Linux's iris_vpu_register_defines.h names them (the processor's block at 0xa0000, the
 * wrapper's at 0xb0000, the wrapper's trust-zone half at 0xc0000, the always-on one at 0xe0000). The names the protocol's
 * code (iris_hfi.c) uses are two of the reference port's, kept.
 */
#define VPU_CPU_CS_A2HSOFTINTCLR        0xa001cu    /* [0] the Xtensa-to-host interrupt, cleared (VPU_WRAPPER_INTR_CLEAR) */
#define VPU_CTRL_INIT                   0xa0048u    /* [0] starts the firmware */
#define VPU_CTRL_STATUS                 0xa004cu    /* [7:0] what it says of that (0x4: the queue region's setting is invalid); [8] PC_READY */
#define VPU_QTBL_INFO                   0xa0050u    /* [0] the queue table is at QTBL_ADDR */
#define VPU_QTBL_ADDR                   0xa0054u
#define VPU_CPU_CS_SCIACMDARG3          0xa0058u    /* written 1 with CTRL_INIT */
#define VPU_SFR_ADDR                    0xa005cu    /* the firmware's last words: their address, and 1 for HFI Gen2 */
#define VPU_UC_REGION_ADDR              0xa0064u    /* where the queues are */
#define VPU_UC_REGION_SIZE              0xa0068u
#define VPU_CPU_CS_H2XSOFTINTEN         0xa0148u
#define VPU_CPU_IC_SOFTINT              0xa0150u    /* [0] ring the Xtensa: a packet is in its queue (VPU_HOST2XTENSA_INTR) */
#define VPU_CPU_CS_AHB_BRIDGE_SYNC_RESET 0xa0160u   /* [0] SW_RESET, [1] HW_RESET_DISABLE */
#define VPU_CPU_CS_X2RPMH               0xa0168u    /* [0] a signal from the Xtensa, [1] the core powered: 0 is "our writes decide" */
#define VPU_VCODEC_SS_IDLE_STATUSN      0x00070u    /* one word per pipe: [22] the pipe is idle */
#define VPU_WRAPPER_INTR_STATUS         0xb000cu    /* [2] the Xtensa's interrupt to the host */
#define VPU_WRAPPER_INTR_MASK           0xb0010u    /* [2] that one masked, [3] the watchdog's */
#define VPU_WRAPPER_DEBUG_BRIDGE_LPI_CONTROL 0xb0054u /* on the way out (iris_vpu33_power_off_controller()) */
#define VPU_WRAPPER_DEBUG_BRIDGE_LPI_STATUS  0xb0058u
#define VPU_WRAPPER_IRIS_CPU_NOC_LPI_CONTROL 0xb005cu
#define VPU_WRAPPER_IRIS_CPU_NOC_LPI_STATUS  0xb0060u
#define VPU_WRAPPER_CORE_POWER_STATUS   0xb0080u    /* [1] the core's power is on */
#define VPU_WRAPPER_CORE_CLOCK_CONFIG   0xb0088u    /* the VPU 3.x's one preset: CORE_CLK_RUN, 0 (iris_vpu_set_preset_registers) */
#define VPU_WRAPPER_TZ_CTL_AXI_CLOCK_CONFIG 0xc0014u /* [0] the AXI clock halted, [1] the clock halted */
#define VPU_WRAPPER_TZ_QNS4PDXFIFO_RESET     0xc0018u /* [0] RESET_HIGH */
#define VPU_WRAPPER_TZ_CPU_STATUS       0xc0010u    /* [0] the firmware waits for an interrupt (read only) */
#define VPU_AON_MVP_NOC_LPI_CONTROL     0xe0000u    /* [0] REQ_POWER_DOWN_PREP */
#define VPU_AON_MVP_NOC_LPI_STATUS      0xe0004u    /* [0] done, [1] denied, [2] active */
#define VPU_AON_MVP_NOC_CORE_SW_RESET   0xe0018u    /* [0] SW_RESET */
#define VPU_AON_MVP_NOC_CORE_CLK_CONTROL 0xe0020u   /* [0] NOC_HALT */
#define VPU_AON_SPARE                   0xe0028u
#define VPU_CTRL_ERROR_STATUS_M         0xfeu

/* apps-smmu@15000000 registers & Stage-1 PTEs */
#define IRIS_SID_NON_PIXEL              0x1940u
#define IRIS_SID_PIXEL                  0x1947u
#define IRIS_SMMU_IDR0                  0x0020u
#define IRIS_SMMU_IDR1                  0x0024u
#define IRIS_SMMU_SMR(n)                (0x0800u + 4u * (n))
#define IRIS_SMMU_S2CR(n)               (0x0c00u + 4u * (n))
#define IRIS_SMMU_GR1_CBAR(n)           (0x0000u + 4u * (n))
#define IRIS_SMMU_GR1_CBA2R(n)          (0x0800u + 4u * (n))
#define IRIS_CB_SCTLR                   0x0000u
#define IRIS_CB_TCR2                    0x0010u
#define IRIS_CB_TTBR0                   0x0020u
#define IRIS_CB_TTBR1                   0x0028u
#define IRIS_CB_TCR                     0x0030u
#define IRIS_CB_MAIR0                   0x0038u
#define IRIS_CB_MAIR1                   0x003cu
#define IRIS_CB_FSR                     0x0058u
#define IRIS_CB_FAR_LO                  0x0060u
#define IRIS_CB_FAR_HI                  0x0064u
#define IRIS_CB_TLBIASID                0x0610u
#define IRIS_CB_TLBSYNC                 0x07f0u
#define IRIS_CB_TLBSTATUS               0x07f4u

/*
 * IOVA layout within [0x25800000, 0xe0000000): where the stock software's non-secure context bank of stream 0x1940 hands out
 * addresses (the tablet's own tree, qcom,vidc@aa00000: non_secure_cb's qcom,iommu-dma-addr-pool 0x25800000 0xba800000; the
 * pixel stream's bank starts at 0x100000, the secure non-pixel one's [0x01000000, 0x25800000): not to be overlapped -- here
 * both streams go through the one context).
 */
#define IRIS_IOVA_UC               0x25800000u
#define IRIS_IOVA_UC_SIZE               0x00300000u
#define IRIS_IOVA_SFR              0x25c00000u
#define IRIS_IOVA_SFR_SIZE              0x00001000u
#define IRIS_IOVA_BITSTREAM        0x26000000u
#define IRIS_IOVA_BITSTREAM_STRIDE      0x01000000u
#define IRIS_IOVA_INTERNAL         0x30000000u
#define IRIS_IOVA_SESSION_STRIDE        0x06000000u
/* where the COMV buffer of a session that the firmware asks more than eight of goes (the K90 port's): after the
 * four sessions' internal buffers, a session's stride each, below the raw buffers */
#define IRIS_IOVA_PSC_COMV_BASE         (IRIS_IOVA_INTERNAL + IRIS_MAX_SESSIONS * IRIS_IOVA_SESSION_STRIDE)
#define IRIS_IOVA_RAW              0x60000000u
#define IRIS_IOVA_RAW_SESSION_STRIDE    0x03000000u
/* the SoC's counter, the firmware's clock (one page: timer@17421000 in the tablet's tree), as a device's page */
#define IRIS_IOVA_DEV_QTIMER            0xffade000u
#define IRIS_PHYS_DEV_QTIMER            0x17421000ULL

/* HFI Gen2 queue constants (indices and q_size in 32-bit dwords) */
#define IRIS_HFI_Q_DWORDS               0x32000u
#define IRIS_HFI_Q_BYTES                (IRIS_HFI_Q_DWORDS * 4u)
#define IRIS_HFI_CMDQ_OFF               0x000001c8u
#define IRIS_HFI_MSGQ_OFF               0x000c81c8u
#define IRIS_HFI_DBGQ_OFF               0x001901c8u

/* HFI Gen2 command, property, and buffer constants */
#define HFI_CMD_INIT                    0x01000001u
#define HFI_CMD_OPEN                    0x01000003u
#define HFI_CMD_CLOSE                   0x01000004u
#define HFI_CMD_START                   0x01000005u
#define HFI_CMD_STOP                    0x01000006u
#define HFI_CMD_DRAIN                   0x01000007u
#define HFI_CMD_RESUME                  0x01000008u
#define HFI_CMD_BUFFER                  0x01000009u
#define HFI_CMD_SUBSCRIBE_MODE          0x0100000bu
#define HFI_CMD_SETTINGS_CHANGE         0x0100000cu

#define HFI_SESSION_ERROR_BEGIN         0x04000000u
#define HFI_SESSION_ERROR_END           0x04ffffffu
#define HFI_SYSTEM_ERROR_BEGIN          0x05000000u
#define HFI_SYSTEM_ERROR_END            0x05ffffffu
#define HFI_FW_FLAGS_SUCCESS            0x00000001u
#define HFI_FW_FLAGS_INFORMATION        0x00000002u
#define HFI_FW_FLAGS_SESSION_ERROR      0x00000004u
#define HFI_FW_FLAGS_SYSTEM_ERROR       0x00000008u
#define HFI_INFO_DATA_CORRUPT           0x06000002u
#define HFI_INFO_BUFFER_OVERFLOW        0x06000004u
#define HFI_INFO_HFI_FLAG_DRAIN_LAST    0x06000006u
#define HFI_INFO_HFI_FLAG_PSC_LAST      0x06000007u
#define HFI_INFO_UNSUPPORTED           0x06000001u

#define HFI_PROP_UBWC_MAX_CHANNELS      0x03000003u
#define HFI_PROP_UBWC_MAL_LENGTH        0x03000004u
#define HFI_PROP_UBWC_HBB               0x03000005u
#define HFI_PROP_UBWC_BANK_SWZL_LEVEL1  0x03000006u
#define HFI_PROP_UBWC_BANK_SWZL_LEVEL2  0x03000007u
#define HFI_PROP_UBWC_BANK_SWZL_LEVEL3  0x03000008u
#define HFI_PROP_UBWC_BANK_SPREADING    0x03000009u

#define HFI_PROP_CODEC                  0x03000100u
#define HFI_PROP_COLOR_FORMAT           0x03000101u
#define HFI_PROP_BITSTREAM_RESOLUTION   0x03000103u
#define HFI_PROP_STAGE                  0x0300010au
#define HFI_PROP_PIPE                   0x0300010bu    /* the core's pipes the session is to use (Linux: num_vpp_pipe) */
#define HFI_PROP_LINEAR_STRIDE_SCANLINE 0x03000104u
#define HFI_PROP_CROP_OFFSETS           0x03000105u
#define HFI_PROP_PROFILE                0x03000107u
#define HFI_PROP_LEVEL                  0x03000108u
#define HFI_PROP_TIER                   0x03000109u
#define HFI_PROP_AV1_FILM_GRAIN_PRESENT   0x03000180u    /* Linux's iris sends 0 and the firmware says whether the stream has any */
#define HFI_PROP_AV1_SUPER_BLOCK_ENABLED  0x03000181u    /* ... and 0, and the firmware says whether the stream's are 128 */
#define HFI_PROP_AV1_OP_POINT            0x03000182u    /* Linux's cap ENH_LAYER_COUNT, 0: the operating point the stream has one of */
#define HFI_PROP_AV1_DRAP_CONFIG         0x03000189u    /* 0: no dynamic refresh of the AV1 pictures */
#define HFI_PROP_WORST_COMPRESSION_RATIO 0x03000174u    /* AV1: told of with the pictures (Linux's dec_output_prop_av1) */
#define HFI_PROP_WORST_COMPLEXITY_FACTOR 0x03000175u
#define HFI_PROP_LUMA_CHROMA_BIT_DEPTH   0x0300010fu
#define HFI_PROP_CODED_FRAMES            0x03000120u
#define HFI_PROP_CABAC_SESSION           0x03000121u
#define HFI_PROP_BUFFER_FW_MIN_OUTPUT_COUNT 0x03000124u
#define HFI_PROP_PIC_ORDER_CNT_TYPE      0x03000128u
#define HFI_PROP_SIGNAL_COLOR_INFO       0x03000155u
#define HFI_PROP_DECODE_ORDER_OUTPUT     0x0300015bu
#define HFI_PROP_PICTURE_TYPE            0x03000162u
#define HFI_PROP_DEC_DEFAULT_HEADER      0x03000168u
#define HFI_PROP_NO_OUTPUT               0x0300016au
#define HFI_PROP_OPB_ENABLE              0x03000184u
#define HFI_PROP_COMV_BUFFER_COUNT      0x03000193u
#define HFI_PROP_BUFFER_HOST_MAX_COUNT   0x03000123u    /* the most bitstream buffers the host keeps (Linux: 64) */
#define HFI_PROP_DEC_START_FROM_RAP_FRAME 0x03000169u   /* decoding begins at a picture that can be shown alone */
#define HFI_PROP_RAW_RESOLUTION        0x03000178u   /* the encoder's (iris_enc.inc): the picture as it is given */
#define HFI_PROP_TOTAL_BITRATE         0x0300013bu
#define HFI_PROP_TOTAL_PEAK_BITRATE    0x0300017cu
#define HFI_PROP_RATE_CONTROL          0x0300012au
#define HFI_PROP_MAX_GOP_FRAMES        0x03000146u
#define HFI_PROP_SEQ_HEADER_MODE       0x03000149u
#define HFI_PROP_REQUEST_SYNC_FRAME    0x03000145u   /* the next picture given is to be a key frame */
#define HFI_PROP_MAX_B_FRAMES          0x03000147u
#define HFI_PROP_FLIP                  0x0300014cu
#define HFI_PROP_IR_RANDOM_PERIOD      0x03000131u
#define HFI_PROP_FRAME_RATE            0x0300010cu

#define HFI_PAYLOAD_NONE                0u
#define HFI_PAYLOAD_U32                 1u
#define HFI_PAYLOAD_U64                 3u
#define HFI_PAYLOAD_Q16                8u
#define HFI_PAYLOAD_STRUCTURE           5u
#define HFI_PAYLOAD_U32_ENUM            9u
#define HFI_PAYLOAD_32_PACKED           10u
#define HFI_PAYLOAD_U32_ARRAY           11u
#define HFI_PAYLOAD_64_PACKED           13u

#define HFI_HOST_FLAGS_NONE             0u
#define HFI_HOST_FLAGS_INTR_REQUIRED    1u
#define HFI_HOST_FLAGS_RESPONSE_REQUIRED 2u
#define HFI_HOST_FLAGS_NON_DISCARDABLE   4u
#define HFI_MODE_PORT_SETTINGS_CHANGE   1u
#define HFI_MODE_PROPERTY               2u
#define HFI_CODEC_DECODE_AVC             1u
#define HFI_CODEC_DECODE_HEVC            3u
#define HFI_CODEC_DECODE_VP9             5u
#define HFI_CODEC_DECODE_AV1             7u
#define HFI_CODEC_ENCODE_AVC            2u
#define HFI_CODEC_ENCODE_HEVC           4u
#define HFI_COLOR_FMT_NV12               1u
#define HFI_COLOR_FMT_P010               3u    /* HFI Gen2: 2 = NV12 UBWC, 3 = P010, 4 = TP10 UBWC */

#define HFI_PORT_NONE                   0u
#define HFI_PORT_BITSTREAM              1u
#define HFI_PORT_RAW                    2u

#define HFI_BUFFER_BITSTREAM            1u
#define HFI_BUFFER_RAW                  2u
#define HFI_BUFFER_DPB                  6u
#define HFI_BUFFER_BIN                  7u
#define HFI_BUFFER_LINE                 8u
#define HFI_BUFFER_COMV                 10u
#define HFI_BUFFER_NON_COMV             11u
#define HFI_BUFFER_PERSIST              12u
#define HFI_BUFFER_PARTIAL_DATA         5u      /* Linux's BUF_PARTIAL: "buffer for AV1 IBC data", by the AV1 formula for any codec */
#define HFI_BUFFER_ARP                9u      /* the encoder's one, as the decoder's PERSIST */
#define HFI_BUFFER_VPSS               13u      /* the encoder's, where a picture is scaled: none is made here */

#define HFI_BUF_HOST_FLAG_RELEASE         0x00000001u  /* the host lets a buffer go: the firmware's answer is waited for */
#define HFI_BUF_FW_FLAG_RELEASE_DONE      0x00000001u  /* the firmware's word that it let it go */
#define HFI_BUF_HOST_FLAGS_CB_NON_SECURE 0x00000200u
#define HFI_BUF_FW_FLAG_READONLY         0x00000010u
#define HFI_BUF_FW_FLAG_LAST             0x10000000u
#define HFI_BUF_FW_FLAG_PSC_LAST          0x20000000u
#define IRIS_RAW_HOST                    0u
#define IRIS_RAW_QUEUED                  1u
#define IRIS_RAW_RETURNED                2u
#define IRIS_RAW_RETURNED_CORRUPT        3u

#define IRIS_MAX_SESSIONS               4u
#define IRIS_RAW_POOL_COUNT             4u
#define IRIS_DPB_POOL_COUNT             6u
#define IRIS_AV1_DPB_COUNT              11u     /* AV1's pictures the firmware keeps: Linux's iris_vpu_dpb_count() has eleven, whatever it asks */
#define IRIS_PSC_COUNT                  13u     /* the values of a port settings change that are kept */

/* The codecs the decoder decodes: H.264, HEVC, and since 2026-12-17 VP9 and AV1 (the encoder's are the first two) */
static inline bool
iris_codec_is_decoder(uint32_t codec)
{
	return codec == IRIS_CODEC_H264 || codec == IRIS_CODEC_HEVC || codec == IRIS_CODEC_VP9 || codec == IRIS_CODEC_AV1;
}

/* The larger of two, of three */
static inline uint32_t
iris_max2(uint32_t a, uint32_t b)
{
	return a > b ? a : b;
}

static inline uint32_t
iris_max3(uint32_t a, uint32_t b, uint32_t c)
{
	return iris_max2(iris_max2(a, b), c);
}
#define IRIS_DEC_COMV_COUNT             8u
/* the encoder's bitstream buffers, given to the firmware together (Linux's MIN_BUFFERS) */
#define IRIS_ENC_OUT_COUNT             4u
#define IRIS_REVIVES_MOST              8u      /* (2026-12-18) the decoder brought up again after the firmware's error: at most so in a run */
/* The picture buffers there can be: four are taken at the open, and what the firmware's least output count
 * asks for at its port settings change is added (the DPB buffer is made anew for as many frames then; it was six
 * at most before -- run 377: a film of 1080p HEVC with B-pictures asked for seven and was refused). */
#define IRIS_RAW_POOL_MAX               16u
#define IRIS_MAX_BITSTREAM_BYTES        (4u * 1024u * 1024u)
#define IRIS_MAX_WIDTH                  4096u
#define IRIS_MAX_HEIGHT                 4096u
#define IRIS_MIN_DIM                    64u
#define IRIS_SMMU_MAX_TABLES            256u

struct hfi_queue_table_header {
	uint32_t version;
	uint32_t size;
	uint32_t qhdr0_offset;
	uint32_t qhdr_size;
	uint32_t num_q;
	uint32_t num_active_q;
	uint8_t  reserved[264];
} __attribute__((packed));

struct hfi_queue_header {
	uint32_t status;
	uint32_t start_addr;
	uint32_t type;
	uint32_t q_size;
	uint32_t pkt_size;
	uint32_t pkt_drop_cnt;
	uint32_t rx_wm;
	uint32_t tx_wm;
	uint32_t rx_req;
	uint32_t tx_req;
	uint32_t rx_irq_status;
	uint32_t tx_irq_status;
	uint32_t read_idx;
	uint32_t write_idx;
} __attribute__((packed));

struct hfi_header {
	uint32_t size;
	uint32_t session_id;
	uint32_t header_id;
	uint32_t reserved[4];
	uint32_t num_packets;
} __attribute__((packed));

struct hfi_packet {
	uint32_t size;
	uint32_t type;
	uint32_t flags;
	uint32_t payload_info;
	uint32_t port;
	uint32_t packet_id;
	uint32_t reserved[2];
} __attribute__((packed));

struct hfi_buffer {
	uint32_t type;
	uint32_t index;
	uint64_t base_address;
	uint32_t addr_offset;
	uint32_t buffer_size;
	uint32_t data_offset;
	uint32_t data_size;
	uint64_t timestamp;
	uint32_t flags;
	uint32_t reserved[5];
} __attribute__((packed));

#ifdef HAKIOS_IRIS_HOST_TEST
typedef uintptr_t vm_offset_t;
#endif

/*
 * mmio_r32(base, off) and mmio_w32(base, off, value): a 32-bit register of a block already mapped at `base'. In the kernel
 * each is one plain "ldr"/"str" in a function of its own (board/mmio.h, HAKIOS_MMIO_EXACT: the SMMU here is the hypervisor's
 * imitation of one, which carries out those forms only); a test's is a plain load and store of its model.
 */
#ifdef HAKIOS_IRIS_HOST_TEST
static inline uint32_t
mmio_r32(vm_offset_t base, uint32_t off)
{
	return *(volatile const uint32_t *)(base + off);
}

static inline void
mmio_w32(vm_offset_t base, uint32_t off, uint32_t value)
{
	*(volatile uint32_t *)(base + off) = value;
}
#else
uint32_t iris_mmio_r32(vm_offset_t base, uint32_t off);
void iris_mmio_w32(vm_offset_t base, uint32_t off, uint32_t value);
#define mmio_r32(base, off)         iris_mmio_r32((base), (off))
#define mmio_w32(base, off, value)  iris_mmio_w32((base), (off), (value))
#endif

struct iris_dma_buf {
	vm_offset_t kva;
	uint32_t    iova;
	uint32_t    size;
};

struct iris_smmu_table {
	vm_offset_t kva;
	uint64_t    pa;
	uint32_t    key;
	uint8_t     level;
};

struct iris_session {
	bool                active;
	bool                opened;
	bool                closing;
	bool                input_queued;
	bool                draining;
	bool                drain_ack;
	bool                drain_last;
	bool                psc_rejected;   /* input PSC failed host checks before RAW START */
	bool                fw_session_error; /* the firmware gave this session up itself (a session error of its own) */
	bool                runtime_psc_rejected; /* the host refused a change of the stream after the pictures' port began */
	bool                is_10bit;       /* HEVC Main 10: the pictures are P010 (two bytes a sample) */
	uint32_t            started_ports;
	uint32_t            drain_packet_id;
	uint32_t            wire_session_id;
	int                 error;
	uint32_t            response_logs;
	int                 owner_pid;
	uint32_t            session_id;
	uint32_t            codec_type;
	uint32_t            width;
	uint32_t            height;
	uint32_t            y_stride;
	uint32_t            y_scanlines;
	uint32_t            uv_stride;
	uint32_t            uv_scanlines;
	uint32_t            raw_frame_size;
	uint32_t            next_input_idx;
	uint32_t            dpb_frame_size;
	uint32_t            dpb_count;
	uint32_t            frames_out;         /* the pictures the process took (said every thirtieth given) */
	uint32_t            raw_count;
	uint32_t            psc_seen;
	uint32_t            psc_values[IRIS_PSC_COUNT];
	struct iris_dma_buf bitstream;
	struct iris_dma_buf intern_bin;
	struct iris_dma_buf intern_comv;
	struct iris_dma_buf psc_comv;       /* the COMV buffer of a session that asked for more than eight, when it did */
	struct iris_dma_buf intern_non_comv;
	struct iris_dma_buf intern_line;
	struct iris_dma_buf intern_persist;
	struct iris_dma_buf intern_partial;    /* the decoder's sixth since 2026-12-17 (VP9, AV1): HFI_BUFFER_PARTIAL_DATA; none: size 0 */
	struct iris_dma_buf intern_dpb;
	struct iris_dma_buf raw[IRIS_RAW_POOL_MAX];
	uint8_t             raw_state[IRIS_RAW_POOL_MAX];
	/* the raw buffers the firmware gave back, in the order it gave them: a ring of indices */
	uint8_t             raw_returned[IRIS_RAW_POOL_MAX];
	uint32_t            raw_returned_head, raw_returned_count;
	struct hfi_buffer   raw_done[IRIS_RAW_POOL_MAX];
	/*
	 * The encoder (iris_enc.inc): a session that makes a bitstream of the pictures given. Its input pictures are raw[] as the
	 * decoder's output pictures are (HFI_BUFFER_RAW, on the RAW port here: the decoder's is the BITSTREAM port),
	 * input_queued saying that one is with the firmware; its internal buffers are the same six places
	 * (intern_dpb: the SCRATCH_2 one, HFI_BUFFER_DPB) and intern_arp; the bitstream comes back in enc_out[] as the
	 * decoder's bitstream goes in (one buffer of it): a frame in each, HFI_BUFFER_BITSTREAM on the BITSTREAM port.
	 */
	bool                encoder;
	uint32_t            frame_rate, bitrate, gop, rate_control;   /* as asked */
	uint32_t            coded_width, coded_height;                /* the bitstream's: aligned as the codec has it */
	uint32_t            enc_frames_in, enc_frames_out, enc_bytes_out;
	uint32_t            enc_slow_said;         /* how many slow frames had the clocks said for them */
	uint32_t            enc_pauses;            /* the sleeps between two looks at the firmware, and what they took in all (us) */
	uint64_t            enc_pause_us;
	uint64_t            enc_consumed_us;       /* when the firmware took the last picture back, in the clock of iris_enc_us(): 0 until then */
	uint64_t            enc_tags[16];         /* the tags of the last sixteen pictures given: the frames come in their order (no B pictures) */
	uint32_t            enc_poll_us, enc_spin_us;   /* as asked: the sleep between the looks, the look without sleeping */
	uint32_t            enc_reply_type, enc_reply_port, enc_reply_serial;   /* the last answer the firmware gave to a command of
	                                          * ours, and how many answers came: an encoder's are told by their type and port, not their packet id */
	uint32_t            enc_picture_type;    /* of the frame that came last, where the firmware said (0: it did not) */
	bool                enc_overflow;        /* the firmware said a frame did not fit its buffer */
	struct iris_dma_buf intern_arp;
	struct iris_dma_buf enc_out[IRIS_ENC_OUT_COUNT];
	uint8_t             enc_out_state[IRIS_ENC_OUT_COUNT];  /* IRIS_RAW_HOST: ours, empty; QUEUED: the firmware's; RETURNED: a frame in it */
	struct hfi_buffer   enc_done[IRIS_ENC_OUT_COUNT];
};

/*
 * How far one boot brings the decoder up (boot-arg iris_hw=N, iris_hw.c): each step does what the one before it did, and
 * more; what a step wrote is read back and said. The default is all of it, on the first process's way to the device.
 */
enum {
	IRIS_HW_OFF = 0,           /* iris_hw=0: nothing is written, the device answers and declines */
	IRIS_HW_LOOK = -1,         /* iris_hw=-1: reads only */
	IRIS_HW_BUS = 1,           /* iris_hw=1: RPMh's two votes, the two gates in the SoC's clock controller, the controller's domain and the bus clocks */
	IRIS_HW_CLOCKS = 2,        /* iris_hw=2: ... and PLL0, the core clock's source, the resets, the decoder's clocks, the core's domain */
	IRIS_HW_SMMU = 3,          /* iris_hw=3: ... and the streams' context in the SMMU */
	IRIS_HW_FIRMWARE = 4,      /* iris_hw=4: ... and the firmware loaded, authenticated, out of reset (it waits for CTRL_INIT) */
	IRIS_HW_ALL = 5,           /* iris_hw=5, the default: ... the firmware started, HFI's system initialization */
};

struct iris_controller {
	bool                    fw_checked;
	bool                    fw_present;
	uint32_t                fw_size;
	const uint8_t          *fw_data;
	uint8_t                *fw_vfs_buf;

	bool                    hw_attempted;
	bool                    hw_ready;
	uint32_t                revives;            /* (2026-12-18) the times the decoder was brought up again after the firmware's error */
	bool                    revive_failed;      /* ... and whether the last of them did not come up: then no more */
	bool                    pas_authed;
	volatile bool           pas_shutdown_required;
	volatile bool           dma_shutdown_unconfirmed;
	bool                    smmu_ready;
	volatile bool           smmu_owned;

	/* the bring-up of this boot: how far it was asked (iris_hw=N), how far it got, and what is to be put back on the
	 * way back to the loader (hakios_iris_quiesce) */
	int32_t                 ladder;
	uint8_t                 reached;
	bool                    rails_voted;
	bool                    put_away;           /* the put-away ended with nothing kept: a second call says so and returns */
	bool                    gcc_gates_as_found[2];
	bool                    gcc_axi0_as_found;
	bool                    pll_was_off;
	bool                    queues_not_cached;  /* the queues' pages: Normal non-cacheable for the processor */
	uint32_t                rails_address[2], rails_at[2];

	vm_offset_t             gcc;
	vm_offset_t             vidcc;
	vm_offset_t             mmio;
	vm_offset_t             smmu;
	vm_offset_t             pas_meta;

	uint32_t                smmu_page;
	uint32_t                smmu_pages;
	uint32_t                smmu_cb;
	uint32_t                smmu_smr_non_pix;
	uint32_t                smmu_smr_pix;
	struct iris_smmu_table  tables[IRIS_SMMU_MAX_TABLES];
	uint32_t                table_count;

	struct iris_dma_buf     uc_region;
	struct iris_dma_buf     sfr_region;
	uint32_t                next_header_id;
	uint32_t                next_packet_id;
	uint32_t                next_wire_session_id;

	struct iris_session     sessions[IRIS_MAX_SESSIONS];
};

extern struct iris_controller g_iris;

void iris_sleep_us(uint32_t us);
void iris_cache_clean_inval(const void *addr, size_t len);
/* A failed allocation may retain pages (kva != 0); cleanup must succeed before reuse. */
bool iris_dma_alloc_map(struct iris_dma_buf *buf, uint32_t iova, uint32_t size, bool cached);
/* False retains the pages and descriptor until TLB invalidation completes. */
bool iris_dma_free_unmap(struct iris_dma_buf *buf);
bool iris_hw_probe_firmware(void);
bool iris_hw_ensure_ready(void);
/* Whether an AV1 session may be tried (iris_av1=1): false by default, the tablet's firmware not making one (iris.c). */
bool iris_av1_permitted(void);
/* After the firmware's error, the decoder put away and up again for the next session (iris_hw.c): refused where it cannot be. */
bool iris_hw_revive(void);
/* The sessions of the dead firmware let go: their kernel memory freed, their slots given back (iris_hfi.c). How many. */
uint32_t iris_abandon_dead_sessions(void);
void hakios_iris_stop(void);           /* iris.c: a run's way out, while the system is still whole (loader_return_timer) */
void iris_hw_put_away_early(void);   /* ... by the way back's own function, the lock of the device held */
/* Asked while the system runs (IRIS_IOC_CYCLE): put away as on the way back to the loader, then up again; no session open. */
bool iris_hw_cycle(uint32_t slow);
/* The clocks, the branches and the domains said while a session runs (read only): iris_hw.c. */
void iris_hw_say_clocks(const char *why);
bool iris_hfi_sys_init(void);
int  iris_hfi_session_open(struct iris_session *s);
int  iris_hfi_decode_frame(struct iris_session *s, struct iris_decode_frame *req);
int  iris_hfi_session_flush(struct iris_session *s);
int  iris_hfi_session_close(struct iris_session *s);
/* The encoder (iris_enc.inc): a session opened with its pictures's size, and one picture given for one frame back. */
int  iris_hfi_enc_open(struct iris_session *s);
int  iris_hfi_encode_frame(struct iris_session *s, struct iris_encode_frame *req);
/* On the way back to the loader (arch/arm64/kernel/loader_return.c): the firmware shut down, the decoder and the clock
 * controller put away as Linux puts them, the streams' context switched off, the votes given back. */
void hakios_iris_quiesce(void);

#endif /* _BSD_DEV_HAKIOS_IRIS_PRIVATE_H_ */
