/* Part of the loader (included by loader.c, not compiled alone): the firmware's power clients, re-asked for.
 *
 * Qualcomm's XBL keeps the display's supply rails as a "client" of its PMIC driver, reached through the firmware's
 * NPA protocol (Node Performance Arena: EFI_NPA_PROTOCOL, 79d6c870-725e-489e-a0a1-27e7a5d0cb35, NpaDxe). Its
 * DisplayDxe creates a client on the resource "/pmic/client/disp_prim" and asks for state 2 once, never letting
 * go; PmicDxe's node then enables the client's rails. In this XBL's PmicDxe the table of disp_prim is ldob2, ldob4
 * and ldob8 (the DSI's two and the panel's I/O), and disp_prim_amoled's those and ldob19 and ldoc3 (the panel's vci
 * and vdd: Android's tree gives the panel L8, L19 and pm_v6c_l3); the millivolts DisplayDxe passes are 880, 1200,
 * 1800 and 3000. None of PmicDxe's clients names ldob11 or ldob16, the two rails Android has on for the touch
 * controller with no consumer of Linux's -- they were taken for the display's 1.8 V and 3.0 V here until the table
 * was read (2026-12-03), and are not: the request below does not reach them. A UEFI that is started after XBL, as
 * Mu-Silicium is by `fastboot boot`, carries the same PmicDxe and NpaDxe afresh, and L11 and L16 read disabled in
 * the kernel that follows (2026-12-03; by what, is not known: the panel's own rails stay on, so it is not the display
 * client's). So the display's request is made again here, in that firmware's context, before the kernel; the touch
 * controller's two rails are the kernel's to vote for (board/nvt.c).
 *
 * What is called is what DisplayDxe calls, with what it calls it (MDPPowerInit in DisplayDxe.efi, 2026-12-03):
 *   +0x10  CreateClient(resource, client, 0x40, 0, 0, &handle)     the client type 0x40, as the display's
 *   +0x28  IssueRequiredRequest(handle, 2)                        state 2, asked and never released
 * Boot-args: pmic_client=0 asks for nothing; pmic_client=NAME asks for that resource instead (the names are the
 * firmware's: "/pmic/client/usb_hs1", ...); pmic_state=N the state asked (2).
 */
struct npa_protocol {
	uint64_t revision;                /* what NpaDxe installs: 0x10003 in this XBL */
	void *define_node;                /* +0x08 */
	void *(*create_sync_client)(const char *resource, const char *client, uint32_t type, uint32_t reserved, void *context,
	    void **handle);              /* +0x10: the handle through the sixth argument and the return */
	void *complete_request;           /* +0x18 */
	void *define_node_again;          /* +0x20 */
	void (*issue_required_request)(void *handle, uint32_t state);  /* +0x28 */
	void *rest[17];                   /* +0x30 on: cancel, destroy, modify, impulse, ... the remoting stubs */
};

static struct npa_protocol *NPA;
static int pmic_client_asked = 1;    /* pmic_client=0: no */
static const char *pmic_client_name = "/pmic/client/disp_prim";
static uint32_t pmic_client_state = 2;

/* ---- the rails themselves, read -------------------------------------------------------------------------------------------------------------
 * Through the PMIC arbiter (version 7; the kernel's board/spmi.h has the layout, and the firmware's first driver reads the
 * same registers through the same block: XnuWatchdogDxe of the u880 package, whose trace the stage's log keeps): the
 * enables (register 0x46) of the display's rails -- L2, L4 and L8, what the request below is for -- and of the four
 * Android has on and the kernel found off: L11, L16, the PM7550BA's 0x3d and the PM8010's 0x24 (and the PM7550BA's
 * 0x4f, which follows the display's state). Read here, where the loader starts: one more point of the timeline.
 * Nothing is written. A read that does not end is given up after a bounded number of looks and said as --. */
#define ARB_CORE                 0x0C400000u
#define ARB_OBSRV                0x0C440000u  /* this system's part of the observer block */
#define ARB_CHANNEL_TABLE        0x2000u      /* a channel's slave and peripheral: [19:8] */
#define OBS_CHANNEL              0x20u
#define CHANNEL_COMMAND          0x00
#define CHANNEL_STATUS           0x08
#define OBSERVER_DATA0           0x18
#define COMMAND_READ             (1u << 27)   /* [11:4] the register, [2:0] bytes - 1 */

static inline uint32_t
arb_read(uint32_t address)
{
	return *(volatile uint32_t *)(uintptr_t)address;
}

static inline void
arb_write(uint32_t address, uint32_t value)
{
	*(volatile uint32_t *)(uintptr_t)address = value;
}

/* register `reg' of the channel `channel', through the observer block: 0xFF when the read did not end */
static uint8_t
arb_channel_read(uint32_t channel, uint8_t reg)
{
	uintptr_t at = ARB_OBSRV + OBS_CHANNEL * channel;
	uint32_t status;

	if ((arb_read(at + CHANNEL_STATUS) & 1) == 0) {
		return 0xff;            /* (a read is going on there that is not ours) */
	}
	arb_write(at + CHANNEL_COMMAND, COMMAND_READ | ((uint32_t)reg << 4));
	for (uint32_t tries = 0; tries < 20000; tries++) {
		status = arb_read(at + CHANNEL_STATUS);
		if (status & 1) {
			return (uint8_t)arb_read(at + OBSERVER_DATA0);
		}
	}
	return 0xff;
}

static void
pmic_rails_said(const char *when)
{
	static const struct { const char *name; uint16_t peripheral; } rails[] = {
		{ "L2", 0x01c2 }, { "L4", 0x01c4 }, { "L8", 0x01c8 }, { "L11", 0x01cb }, { "L16", 0x01d0 },
		{ "0x3d", 0x073d }, { "0x4f", 0x074f }, { "0x24", 0x0c24 },
	};
	uint32_t version = arb_read(ARB_CORE), count = arb_read(ARB_CORE + 4) & 0x7ff;

	if ((version >> 28) != 7 || count == 0 || count > 1024) {      /* (0x70010000: the version is the top nibble) */
		print("pmic: the rails %s: not read, the arbiter says %x and %x channels\n", when, (uint64_t)version, (uint64_t)count);
		return;
	}
	print("pmic: the rails' enables (register 0x46) %s:", when);
	for (unsigned r = 0; r < sizeof rails / sizeof rails[0]; r++) {
		uint32_t channel, map = 0;

		for (channel = 0; channel < count; channel++) {
			map = arb_read(ARB_CORE + ARB_CHANNEL_TABLE + 4 * channel);
			if (((map >> 8) & 0xfff) == rails[r].peripheral) {
				break;
			}
		}
		if (channel < count) {
			uint8_t value = arb_channel_read(channel, 0x46);

			print(" %s %x%x", rails[r].name, (uint64_t)(value >> 4), (uint64_t)(value & 0xf));   /* (the loader's print has no width) */
		} else {
			print(" %s --", rails[r].name);
		}
	}
	print("\n");
}

static void
pmic_clients_on(void)
{
	static const efi_guid npa_guid = { 0x79d6c870, 0x725e, 0x489e, { 0xa0, 0xa1, 0x27, 0xe7, 0xa5, 0xd0, 0xcb, 0x35 } };
	efi_status status;
	void *handle = NULL;

	pmic_rails_said("as the loader starts");
	if (!pmic_client_asked) {
		return;
	}
	status = BS->locate_protocol(&npa_guid, NULL, (void **)&NPA);
	if (EFI_ERROR(status) || NPA == NULL || NPA->create_sync_client == NULL || NPA->issue_required_request == NULL) {
		print("pmic: the firmware has no NPA protocol (%x): the display's power client is not asked for\n", status);
		return;
	}
	NPA->create_sync_client(pmic_client_name, "xnuloader", 0x40, 0, 0, &handle);
	print("pmic: NPA %x: a client on %s, handle %x; state %d asked\n", NPA->revision, (uint64_t)(uintptr_t)pmic_client_name,
	    (uint64_t)(uintptr_t)handle, (uint64_t)pmic_client_state);
	if (handle != NULL) {
		NPA->issue_required_request(handle, pmic_client_state);
	}
	pmic_rails_said("after the display's client was asked");
}
