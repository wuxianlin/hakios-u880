/* Part of the loader (included by loader.c, not compiled alone): Linux, the mainline kernel, started from the resident area ("oem linux"). */
/* ------------------------------------------------------------------------ */
/* Linux from the resident area ("oem linux")                                */

/*
 * A bundle, as devices/u880/tools/linux-bundle.py makes it and dsu-put.sh gives a place to: the Linux kernel of
 * the Alldocube U880 (the mainline port's), its device tree, an initial ram disk and the kernel's command line. It
 * is read as the Darwin system image is ("oem dsu load": the first bytes of the DSU image, into the resident area,
 * which is inside the loader's claimed window: nothing the firmware hands out lands on it) and started as what it
 * is, a UEFI application: Linux's EFI stub takes the device tree from a configuration table, asks for the ram disk
 * on a device path of its own with a LoadFile2 protocol, reads the command line from its load options, and exits
 * the boot services itself. This loader is then the kernel's boot manager, and the firmware boots it.
 *
 *   "oem linux"                      look at what the resident area holds and say whether it can be started (reads
 *                                    nothing; the firmware's memory map is in the log with it)
 *   "oem linux go [SECS]"            start it. SECS, decimal, goes at the end of its command line as hakios_secs=SECS:
 *                                    how long the ram disk's init lets the session last, by its own clock
 *   "oem linux go unguarded [SECS]"  the same with the hypervisor's watchdog not armed: no way back but the power key
 *
 * What brings the tablet back is the hypervisor's watchdog (watchdog.c), set to its longest time just before the
 * kernel starts and not fed by this loader from then on. The kernel has a driver for it (qcom-gh-virt-wdt.c): its
 * watchdog core feeds it until user space opens /dev/watchdog, and stops feeding it if nobody does. A kernel that
 * hangs, a start that fails once the boot services are gone, an init that dies: the watchdog's, and Android again
 * -- the path the loader itself has when it hangs. The stub's is the first ExitBootServices() this tablet has been
 * asked for by this loader: the kernel is started only with the watchdog armed, or with "unguarded" said out loud.
 */

#define LINUX_BUNDLE_MAGIC      "HAKILNX1"
#define LINUX_BUNDLE_PAGE       4096u           /* the header, and every piece, at this many bytes apart */
#define LINUX_WDT_MS            65000u          /* the hypervisor takes 16 bits of milliseconds */
#define LINUX_CMDLINE_MAX       4096u

struct linux_bundle {
	char magic[8];
	uint32_t version;
	uint32_t header_size;
	uint32_t flags;
	uint32_t reserved;
	uint64_t total_size;                        /* of the bundle: what "oem dsu load" read */
	uint64_t kernel_offset, kernel_size;
	uint64_t dtb_offset, dtb_size;
	uint64_t initrd_offset, initrd_size;
	uint64_t cmdline_offset, cmdline_size;      /* bytes of text, no end */
};

static struct {
	const uint8_t *kernel, *dtb, *initrd;
	char cmdline[LINUX_CMDLINE_MAX];            /* the bundle's, ended */
	uint64_t kernel_size, dtb_size, initrd_size;
	int startable;
} linux_boot;

static uint32_t
bytes32(const uint8_t *p, int big)
{
	return big ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3] :
	    (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t
bytes16(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

/* The piece called NAME, OFFSET bytes into the bundle and SIZE long: a page apart, after what came before (*END), and
 * inside the bundle. 1 and *END past it; 0 and a line in the log. */
static int
bundle_piece(const char *name, uint64_t offset, uint64_t size, uint64_t *end, const struct linux_bundle *b)
{
	if (offset % LINUX_BUNDLE_PAGE != 0 || offset < *end || offset > b->total_size || size > b->total_size - offset) {
		print("linux: the %s is not where it should be (%x, %d bytes): not a whole bundle\n", name, offset, size);
		return 0;
	}
	*end = offset + size;
	return 1;
}

/*
 * What the resident area holds, into the log, and into "linux": 1 when it is a bundle that can be started. The kernel
 * is looked at as the firmware will look at it (a PE image: LoadImage()'s business), and as Linux's is (the arm64
 * Image's own mark); the device tree by its magic; the ram disk by what the kernel unpacks.
 */
static int
linux_bundle_look(void)
{
	static const uint8_t gzip[2] = { 0x1f, 0x8b }, zstd[4] = { 0x28, 0xb5, 0x2f, 0xfd }, xz[6] = { 0xfd, 0x37, 0x7a, 0x58, 0x5a };
	const struct linux_bundle *b = (const struct linux_bundle *)(win_base + RESIDENT_RD_OFFSET);
	const uint8_t *k;
	const char *form;
	uint64_t end = LINUX_BUNDLE_PAGE;
	uint32_t pe;

	memset(&linux_boot, 0, sizeof linux_boot);
	if (win_size == 0 || resident_rd_size < LINUX_BUNDLE_PAGE) {
		print("linux: nothing in the resident area: \"oem dsu load SIZE\" reads a bundle there first\n");
		return 0;
	}
	if (memcmp(b->magic, LINUX_BUNDLE_MAGIC, 8) != 0) {
		print("linux: the resident area holds no Linux bundle (a Darwin system image, or something else)\n");
		return 0;
	}
	print("linux: a bundle of version %d, %d bytes of the %d read\n", (uint64_t)b->version, b->total_size, resident_rd_size);
	if (b->version != 1 || b->header_size != LINUX_BUNDLE_PAGE || b->total_size % LINUX_BUNDLE_PAGE != 0 ||
	    b->total_size > resident_rd_size || b->total_size < b->header_size) {
		print("linux: not a bundle this loader reads (version %d, header %x, %d bytes for %d read)\n",
		    (uint64_t)b->version, (uint64_t)b->header_size, b->total_size, resident_rd_size);
		return 0;
	}
	if (!bundle_piece("kernel", b->kernel_offset, b->kernel_size, &end, b) ||
	    !bundle_piece("device tree", b->dtb_offset, b->dtb_size, &end, b) ||
	    !bundle_piece("ram disk", b->initrd_offset, b->initrd_size, &end, b) ||
	    !bundle_piece("command line", b->cmdline_offset, b->cmdline_size, &end, b)) {
		return 0;
	}
	linux_boot.kernel = (const uint8_t *)b + b->kernel_offset;
	linux_boot.kernel_size = b->kernel_size;
	linux_boot.dtb = (const uint8_t *)b + b->dtb_offset;
	linux_boot.dtb_size = b->dtb_size;
	linux_boot.initrd = (const uint8_t *)b + b->initrd_offset;
	linux_boot.initrd_size = b->initrd_size;
	print("linux: kernel %d bytes at %x, device tree %d bytes at %x, ram disk %d bytes at %x, command line %d bytes\n",
	    linux_boot.kernel_size, (uint64_t)(uintptr_t)linux_boot.kernel, linux_boot.dtb_size, (uint64_t)(uintptr_t)linux_boot.dtb,
	    linux_boot.initrd_size, (uint64_t)(uintptr_t)linux_boot.initrd, b->cmdline_size);

	/* the kernel: the arm64 Image, which with the EFI stub is a PE image too */
	k = linux_boot.kernel;
	if (linux_boot.kernel_size < LINUX_BUNDLE_PAGE || k[0] != 'M' || k[1] != 'Z' || bytes32(k + 56, 0) != 0x644d5241u) {
		print("linux: the kernel is not the arm64 Image of a Linux with the EFI stub\n");
		return 0;
	}
	pe = bytes32(k + 0x3c, 0);
	if (pe > linux_boot.kernel_size - 0x100 || memcmp(k + pe, "PE\0\0", 4) != 0 || bytes16(k + pe + 4) != 0xaa64 ||
	    bytes16(k + pe + 24) != 0x20b || bytes16(k + pe + 24 + 68) != 10) {
		print("linux: the kernel's PE header is not an arm64 EFI application's (header at %x)\n", (uint64_t)pe);
		return 0;
	}
	/* the device tree */
	if (linux_boot.dtb_size < 8 || bytes32(linux_boot.dtb, 1) != 0xd00dfeedu || bytes32(linux_boot.dtb + 4, 1) > linux_boot.dtb_size) {
		print("linux: the device tree is not a device tree blob\n");
		return 0;
	}
	/* the ram disk: by what the kernel unpacks */
	if (linux_boot.initrd_size >= 6 && memcmp(linux_boot.initrd, "070701", 6) == 0) {
		form = "a cpio archive";
	} else if (linux_boot.initrd_size >= 6 && memcmp(linux_boot.initrd, xz, 6) == 0) {
		form = "xz";
	} else if (linux_boot.initrd_size >= 4 && memcmp(linux_boot.initrd, zstd, 4) == 0) {
		form = "zstd";
	} else if (linux_boot.initrd_size >= 2 && memcmp(linux_boot.initrd, gzip, 2) == 0) {
		form = "gzip";
	} else {
		print("linux: the ram disk is in no form the kernel unpacks (not cpio, gzip, xz or zstd)\n");
		return 0;
	}
	print("linux: the ram disk is %s, the device tree a blob of %d bytes\n", form, bytes32(linux_boot.dtb + 4, 1));
	if (b->cmdline_size >= LINUX_CMDLINE_MAX - 64) {
		print("linux: the command line is too long (%d bytes)\n", b->cmdline_size);
		return 0;
	}
	for (uint64_t i = 0; i < b->cmdline_size; i++) {
		char c = (char)((const uint8_t *)b + b->cmdline_offset)[i];

		if (c < 0x20 || c > 0x7e) {
			print("linux: the command line is not plain text\n");
			return 0;
		}
		linux_boot.cmdline[i] = c;
	}
	linux_boot.cmdline[b->cmdline_size] = 0;
	print("linux: the command line (%d bytes): %s\n", b->cmdline_size, linux_boot.cmdline);
	linux_boot.startable = 1;
	return 1;
}

/*
 * The device path Linux's EFI stub asks for its ram disk on: the vendor node with the GUID it knows, and the end.
 * Nothing in the firmware has it: the protocol below is installed with it. (The kernel is loaded with no device
 * path, as the firmware's own stage loads the loader: LoadImage(FALSE, the loader's own image handle, NULL, the
 * image, its size, &handle) -- a parent image handle it insists on, where edk2's DxeCore does not: given NULL there,
 * it answered the first Linux start's LoadImage with EFI_INVALID_PARAMETER, 2026-12-05.)
 */
static const struct {
	efi_device_path vendor;
	efi_guid guid;
	efi_device_path end;
} linux_initrd_path = {
	{ 4 /* media */, 10 /* vendor */, { 20, 0 } },
	LINUX_EFI_INITRD_MEDIA_GUID,
	{ 0x7f, 0xff, { 4, 0 } },
};

/* LoadFile2 for the stub: the ram disk of the bundle. Asked for its size, then for itself. */
// (installed with the device path below in one InstallMultipleProtocolInterfaces: the firmware takes that call, and took
// no InstallProtocolInterface of the first Linux start's -- its interface type was given as 1, EFI_ABSTRACT_PROTOCOL)
static efi_status EFIAPI
linux_initrd_load(efi_load_file2 *self, efi_device_path *path, uint8_t boot_policy, uint64_t *size, void *buffer)
{
	(void)self;
	(void)path;
	(void)boot_policy;
	if (buffer == NULL) {
		*size = linux_boot.initrd_size;
		return EFI_BUFFER_TOO_SMALL;
	}
	if (*size < linux_boot.initrd_size) {
		*size = linux_boot.initrd_size;
		return EFI_BUFFER_TOO_SMALL;
	}
	memcpy(buffer, linux_boot.initrd, (size_t)linux_boot.initrd_size);
	*size = linux_boot.initrd_size;
	return 0;
}

/*
 * What the firmware says to the services "oem linux" starts the kernel with, tried on handles of their own and said
 * in the log: the first Linux start on the Alldocube U880 (2026-12-05) was refused by InstallProtocolInterface with
 * EFI_INVALID_PARAMETER: its interface type had been given as 1, EFI_ABSTRACT_PROTOCOL, where the firmware takes 0 only.
 */
static void
linux_services_said(void)
{
	static const efi_guid mine = LINUX_BUNDLE_IMAGE_GUID;      /* this port's own: no protocol of the firmware's */
	static const efi_guid dp = EFI_DEVICE_PATH_GUID, lf2 = EFI_LOAD_FILE2_PROTOCOL_GUID;
	static uint8_t thing;
	static efi_load_file2 load_file = { linux_initrd_load };
	efi_handle h = NULL, h2 = NULL;
	void *iface = NULL;
	efi_status a, b, c, d, e, f, g, i, j;

	print("linux: the firmware's services, tried on handles of their own (InstallProtocolInterface is at %x)\n",
	    (uint64_t)(uintptr_t)BS->install_protocol_interface);
	a = ((efi_status (EFIAPI *)(efi_handle *, const efi_guid *, uint32_t, void *))BS->install_protocol_interface)(&h, &mine,
	    EFI_NATIVE_INTERFACE, &thing);
	b = BS->handle_protocol(h, &mine, &iface);
	c = ((efi_status (EFIAPI *)(efi_handle, const efi_guid *, void *))BS->uninstall_protocol_interface)(h, &mine, &thing);
	print("linux:   a protocol of this port's on a new handle: install %x (handle %x), handle %x (the interface %x), uninstall %x\n",
	    a, (uint64_t)(uintptr_t)h, b, (uint64_t)(uintptr_t)iface, c);
	h = NULL;
	d = ((efi_status (EFIAPI *)(efi_handle *, const efi_guid *, uint32_t, void *))BS->install_protocol_interface)(&h, &dp,
	    EFI_NATIVE_INTERFACE, (void *)&linux_initrd_path);
	e = ((efi_status (EFIAPI *)(efi_handle *, const efi_guid *, uint32_t, void *))BS->install_protocol_interface)(&h, &lf2,
	    EFI_NATIVE_INTERFACE, &load_file);
	f = ((efi_status (EFIAPI *)(efi_handle, const efi_guid *, void *))BS->uninstall_protocol_interface)(h, &lf2, &load_file);
	g = ((efi_status (EFIAPI *)(efi_handle, const efi_guid *, void *))BS->uninstall_protocol_interface)(h, &dp,
	    (void *)&linux_initrd_path);
	print("linux:   the ram disk's device path, then its LoadFile2, on one new handle: %x, %x (handle %x); uninstall %x, %x\n",
	    d, e, (uint64_t)(uintptr_t)h, f, g);
	i = ((efi_status (EFIAPI *)(efi_handle *, ...))BS->install_multiple_protocol_interfaces)(&h2, &dp, &linux_initrd_path, &lf2,
	    &load_file, NULL);
	j = ((efi_status (EFIAPI *)(efi_handle, ...))BS->uninstall_multiple_protocol_interfaces)(h2, &dp, &linux_initrd_path, &lf2,
	    &load_file, NULL);
	print("linux:   the two by InstallMultipleProtocolInterfaces: %x (handle %x); uninstall %x\n", i, (uint64_t)(uintptr_t)h2, j);
}

/*
 * What the stub says on the firmware's console, into the log: its own messages ("EFI stub: ..."), which otherwise are
 * on the tablet's screen only -- and that screen is gone with the reset a fault in the stub ends in. The firmware's
 * OutputString is put back when the stub gives the kernel back; a fault in the stub is the exception hook's
 * (exception.c), which flushes this log to the tablet's logdump partition before it resets: devices/u880/tools/
 * logdump.sh, read before any other start of the loader, has what the stub said and where it stopped.
 */
static efi_status (EFIAPI *firmware_output_string)(efi_text_output *self, const char16 *str);
static int console_caught;         /* what the hook itself puts out (print() goes to the console too) is not caught again */

static efi_status EFIAPI
console_hook(efi_text_output *self, const char16 *str)
{
	char text[513];
	unsigned n = 0;

	if (!console_caught && str != NULL) {
		console_caught = 1;
		for (; str[n] != 0 && n < sizeof(text) - 1; n++) {
			char16 c = str[n];

			text[n] = c == '\n' || c == '\r' || c == '\t' || (c >= 0x20 && c < 0x7f) ? (char)c : '?';
		}
		text[n] = 0;
		if (n != 0) {
			print("linux: the stub says: %s", text);
		}
		console_caught = 0;
	}
	return firmware_output_string(self, str);
}

/* A line the stub left, in UTF-16 and perhaps without an end: into the log as text */
static void
print_utf16(const char16 *s, uint64_t bytes)
{
	char text[201];
	unsigned n = 0;

	for (; bytes >= sizeof(char16) && s[n] != 0 && n < sizeof(text) - 1; bytes -= sizeof(char16)) {
		text[n] = s[n] >= 0x20 && s[n] < 0x7f ? (char)s[n] : '?';
		n++;
	}
	text[n] = 0;
	print("linux: the stub said: %s\n", text);
}

/* The bundle started: the hypervisor's watchdog at its longest time first, then the stub's, which never returns. */
static void
linux_start(int guarded, uint64_t secs, int secs_given)
{
	static const efi_guid dtb_guid = DEVICE_TREE_GUID, device_path_guid = EFI_DEVICE_PATH_GUID;
	static const efi_guid loaded_image_guid = LOADED_IMAGE_PROTOCOL_GUID, load_file2_guid = EFI_LOAD_FILE2_PROTOCOL_GUID;
	static efi_load_file2 initrd_load_file = { linux_initrd_load };
	static char16 load_options[LINUX_CMDLINE_MAX];  /* (static: a page of a frame would want __chkstk, which is not here) */
	static char cmdline[LINUX_CMDLINE_MAX];
	efi_handle initrd = NULL, kernel = NULL;
	void *loaded_image = NULL, *exit_data = NULL;
	uint64_t exit_data_size = 0, n = 0;
	efi_status s;

	if (!linux_bundle_look()) {
		fb_reply("FAIL", "no Linux bundle to start (see oem log)");
		return;
	}
	if (guarded && !wdt_armed) {
		print("linux: the hypervisor's watchdog is not armed: started, this kernel would have no way back but the power key\n");
		print("linux: not started (\"oem linux go unguarded\" starts it all the same)\n");
		fb_reply("FAIL", "the watchdog is not armed (see oem log)");
		return;
	}
	if (secs_given) {
		format_into(cmdline, sizeof(cmdline), "%s hakios_secs=%d", linux_boot.cmdline, secs);
	} else {
		format_into(cmdline, sizeof(cmdline), "%s", linux_boot.cmdline);
	}
	for (; cmdline[n]; n++) {
		load_options[n] = (uint8_t)cmdline[n];
	}
	load_options[n++] = 0;

	s = ((efi_status (EFIAPI *)(const efi_guid *, void *))BS->install_configuration_table)(&dtb_guid, (void *)linux_boot.dtb);
	if (EFI_ERROR(s)) {
		print("linux: the device tree could not be made a configuration table (%x)\n", s);
		fb_reply("FAIL", "no configuration table (see oem log)");
		return;
	}
	/* the two on the one handle, in the one call the firmware is known to take (seen on the tablet, 2026-12-05) */
	s = ((efi_status (EFIAPI *)(efi_handle *, ...))BS->install_multiple_protocol_interfaces)(&initrd, &device_path_guid,
	    &linux_initrd_path, &load_file2_guid, &initrd_load_file, NULL);
	if (EFI_ERROR(s)) {
		print("linux: the ram disk's protocol could not be installed (%x)\n", s);
		fb_reply("FAIL", "no LoadFile2 (see oem log)");
		return;
	}

	fb_reply("OKAY", "linux: starting");
	print("== Linux started over USB: the hypervisor's watchdog at %d ms, fed by nobody from here ==\n", (uint64_t)LINUX_WDT_MS);
	set_result("linux", secs, 0);
	wdt_set_ms(LINUX_WDT_MS);
	s = ((efi_status (EFIAPI *)(uint8_t, efi_handle, efi_device_path *, void *, uint64_t, efi_handle *))BS->load_image)(0, IMAGE,
	    NULL, (void *)linux_boot.kernel, linux_boot.kernel_size, &kernel);
	if (EFI_ERROR(s)) {
		print("linux: LoadImage failed (%x)\n", s);
	} else if (EFI_ERROR(s = BS->handle_protocol(kernel, &loaded_image_guid, &loaded_image)) || loaded_image == NULL) {
		print("linux: the kernel's image has no loaded image protocol (%x)\n", s);
	} else {
			efi_loaded_image *li = loaded_image;

		li->load_options = n > 1 ? load_options : NULL;      /* (no command line of the bundle's: the device tree's own) */
		li->load_options_size = n > 1 ? n * sizeof(char16) : 0;
		print("linux: the kernel's image at %x, %d bytes; the stub is started (where a fault of its own is the exception "
		    "hook's, and this log goes to logdump)\n", (uint64_t)(uintptr_t)li->image_base, li->image_size);
		if (ST->con_out != NULL && ST->con_out->output_string != NULL) {
			firmware_output_string = ST->con_out->output_string;
			ST->con_out->output_string = console_hook;
		}
		s = ((efi_status (EFIAPI *)(efi_handle, uint64_t *, void **))BS->start_image)(kernel, &exit_data_size, &exit_data);
		/* here only when the stub gave the kernel back before it took the tablet over */
		ST->con_out->output_string = firmware_output_string;
		print("linux: StartImage returned %x\n", s);
		if (exit_data != NULL) {
			print_utf16((const char16 *)exit_data, exit_data_size);
		}
		((efi_status (EFIAPI *)(efi_handle))BS->unload_image)(kernel);
	}
	wdt_set_ms(WDT_BITE_MS);
	set_result("linux-failed", 0, s);
}

static void
linux_command(char *cmd)
{
	const char *c = cmd + 9;                    /* past "oem linux" */
	uint64_t secs = 0;
	int secs_given = 0, guarded = 1;

	while (*c == ' ') {
		c++;
	}
	if (*c == 0) {
		log_len = 0;
		print("== Linux bundle (usb) ==\n");
		linux_services_said();
		if (linux_bundle_look()) {
			if (wdt_armed) {
				print("linux: the hypervisor's watchdog is armed: a kernel that hangs comes back\n");
			} else {
				print("linux: the hypervisor's watchdog is not armed: \"oem linux go\" refuses, \"oem linux go unguarded\" does not\n");
			}
			print("linux: ready\n");
		}
		print_memory_map();
		fb_reply("OKAY", "");
		return;
	}
	if (!starts_with(c, "go")) {
		fb_reply("FAIL", "oem linux [go [unguarded] [SECS]]");
		return;
	}
	c += 2;
	while (*c == ' ') {
		c++;
	}
	if (starts_with(c, "unguarded")) {
		guarded = 0;
		c += 9;
		while (*c == ' ') {
			c++;
		}
	}
	if (*c != 0) {
		if (!number_given(&c, 10, &secs) || *c != 0 || secs > 86400) {
			fb_reply("FAIL", "oem linux go [unguarded] [SECS, a number of seconds]");
			return;
		}
		secs_given = 1;
	}
	linux_start(guarded, secs, secs_given);
}
