/*
 * The Linux bundle as the loader reads it and starts it (arch/arm64/boot/src/linux_boot.c), compiled as it is into a host
 * program. The bundle is one file -- the kernel, its device tree, a ram disk and the command line, each a page apart --
 * as devices/u880/tools/linux-bundle.py makes it and "oem dsu load" reads into the resident area. Here is tried what
 * "oem linux" makes of a whole one and of a damaged one, and what it asks of the firmware to start one, with the
 * firmware's services standing in as functions of this program's.
 *
 *   loader_linux_test SCENARIO
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "efi.h"

/* the loader has its own memset, memcpy and memcmp (it links no library): under other names here, beside the host's */
#define memset loader_memset
#define memcpy loader_memcpy
#define memcmp loader_memcmp
#define memmove loader_memmove
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"

#include "src/conventions.h"
#include "src/base.c"

static char said[65536];
static uint32_t log_len;

static void
said_put(char c, void *unused)
{
	size_t n = strlen(said);

	(void)unused;
	if (n + 1 < sizeof(said)) {
		said[n] = c;
		said[n + 1] = 0;              /* (a new line begins where the last one was begun again: nothing of it stays) */
	}
}

static void
print(const char *format, ...)
{
	__builtin_va_list ap;

	__builtin_va_start(ap, format);
	format_with(said_put, NULL, format, ap);
	__builtin_va_end(ap);
}

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

/* what the parts before the Linux part give it: the kernel's window with the resident area in it (window.c), the watchdog
 * (watchdog.c), the commands' answers (usb.c), a number of a command (payload.c), the log's length (logstore.c) */
static uint64_t win_base, win_size, resident_rd_size;
static int wdt_armed = 1;
#define WDT_BITE_MS        30000u
static unsigned wdt_ms[8], wdt_ms_n;

static void
wdt_set_ms(uint64_t ms)
{
	if (wdt_armed && wdt_ms_n < sizeof(wdt_ms) / sizeof(wdt_ms[0])) {    /* (the loader's sets it only when armed) */
		wdt_ms[wdt_ms_n++] = (unsigned)ms;
	}
}

static char reply_code[16], reply_text[64], result[64];

static void
fb_reply(const char *code, const char *text)
{
	snprintf(reply_code, sizeof(reply_code), "%s", code);
	snprintf(reply_text, sizeof(reply_text), "%s", text);
	reply_code[15] = reply_text[63] = 0;
}

static void
set_result(const char *what, uint64_t a, uint64_t b)
{
	snprintf(result, sizeof(result), "%s %llu %llx", what, (unsigned long long)a, (unsigned long long)b);
}

static int
starts_with(const char *s, const char *prefix)
{
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

static int
number_given(const char **text, unsigned base, uint64_t *value)
{
	char *end;

	while (**text == ' ') {
		(*text)++;
	}
	if (!isdigit((unsigned char)**text)) {
		return 0;
	}
	*value = strtoull(*text, &end, base);
	if (*end != 0 && *end != ' ') {
		return 0;
	}
	while (*end == ' ') {
		end++;
	}
	*text = end;
	return 1;
}

/* the firmware's console: OutputString swapped for the stub's sake, and back when the stub is done with it */
static efi_status EFIAPI the_output_string(efi_text_output *self, const char16 *str)
{
	(void)self;
	(void)str;
	return 0;
}

static efi_text_output the_con_out = { .output_string = the_output_string };
static efi_system_table the_system_table = { .con_out = &the_con_out };

/* the firmware's services linux_boot.c calls, as functions here: what they were asked, and whether they answer well */
static const efi_guid device_path_guid = EFI_DEVICE_PATH_GUID, load_file2_guid = EFI_LOAD_FILE2_PROTOCOL_GUID;
static const efi_guid loaded_image_guid = LOADED_IMAGE_PROTOCOL_GUID, device_tree_guid = DEVICE_TREE_GUID;
static const efi_guid initrd_media_guid = LINUX_EFI_INITRD_MEDIA_GUID;
static efi_boot_services services;
static efi_loaded_image the_loaded_image;
static efi_device_path *installed_path;
static efi_load_file2 *installed_load_file2;
static efi_guid installed_table_guid;
static void *installed_table;
static uint64_t map_said;
	static unsigned wdt_sets_at_start;
static unsigned loads, starts, unloads, installs;
static efi_status answer_load_image, answer_start_image, answer_install_table;
static const uint8_t *loaded_from;
static uint64_t loaded_size;
/* what the kernel's image was given: the loaded image protocol's fields themselves */
#define the_options        ((const char16 *)the_loaded_image.load_options)
#define the_options_size   the_loaded_image.load_options_size
static const uint8_t *initrd_fetched;
static uint64_t initrd_fetched_size, initrd_asked;

static efi_status EFIAPI
install_configuration_table(const efi_guid *guid, void *table)
{
	installs++;
	if (answer_install_table) {
		return answer_install_table;
	}
	installed_table_guid = *guid;
	installed_table = table;
	return 0;
}

/*
 * The firmware's own DxeCore: EFI_NATIVE_INTERFACE (0) alone is taken -- 1 is EFI_ABSTRACT_PROTOCOL, refused with
 * EFI_INVALID_PARAMETER, which is what the tablet's did with the first Linux start -- and a protocol once on a handle.
 */
static void
protocol_installed(const efi_guid *guid, void *iface)
{
	if (memcmp(guid, &device_path_guid, sizeof(*guid)) == 0) {
		installed_path = iface;
	} else if (memcmp(guid, &load_file2_guid, sizeof(*guid)) == 0) {
		installed_load_file2 = iface;
	}                      /* (the test's own GUID, which the look at the services installs: nothing to keep) */
}

static efi_status EFIAPI
install_protocol_interface(efi_handle *handle, const efi_guid *guid, uint32_t type, void *iface)
{
	installs++;
	if (type != EFI_NATIVE_INTERFACE || *handle != NULL) {
		return 0x8000000000000002ULL;               /* EFI_INVALID_PARAMETER */
	}
	protocol_installed(guid, iface);
	*handle = (efi_handle)(uintptr_t)0x1234;
	return 0;
}

static unsigned uninstalls;

static efi_status EFIAPI
uninstall_protocol_interface(efi_handle handle, const efi_guid *guid, void *iface)
{
	(void)guid;
	(void)iface;
	if (handle == NULL) {
		return 0x8000000000000002ULL;
	}
	uninstalls++;
	return 0;
}

static efi_status EFIAPI
uninstall_multiple_protocol_interfaces(efi_handle handle, ...)
{
	if (handle == NULL) {
		return 0x8000000000000002ULL;
	}
	uninstalls++;
	return 0;
}

/* the firmware's: GUID, interface, GUID, interface, ..., a NULL end; all of them on the one handle */
static efi_status EFIAPI
install_multiple_protocol_interfaces(efi_handle *handle, ...)
{
	__builtin_va_list ap;
	const efi_guid *guid;
	bool refuse = answer_install_table != 0;

	installs++;
	__builtin_va_start(ap, handle);
	while ((guid = __builtin_va_arg(ap, const efi_guid *)) != NULL) {
		protocol_installed(guid, __builtin_va_arg(ap, void *));
	}
	__builtin_va_end(ap);
	if (refuse) {
		return 0x8000000000000002ULL;
	}
	*handle = (efi_handle)(uintptr_t)0x1234;
	return 0;
}

static efi_status EFIAPI
load_image(uint8_t policy, efi_handle parent, efi_device_path *path, void *source, uint64_t size, efi_handle *image)
{
	(void)policy;
	(void)parent;
	loads++;
	/* (the tablet's firmware: a parent image handle it insists on -- NULL there is EFI_INVALID_PARAMETER -- and, as its own
	 * stage loads the loader, no device path with an image in memory) */
	CHECK(parent == IMAGE, "LoadImage was given %p for the parent image handle, not the loader's own", (void *)(uintptr_t)parent);
	CHECK(path == NULL, "LoadImage was given a device path");
	if (answer_load_image) {
		return answer_load_image;
	}
	loaded_from = source;
	loaded_size = size;
	*image = (efi_handle)(uintptr_t)0x5678;
	return 0;
}

static efi_status EFIAPI
start_image(efi_handle image, uint64_t *exit_data_size, void **exit_data)
{
	uint64_t size = 0;

	(void)image;
	starts++;
	wdt_sets_at_start = wdt_ms_n;
	if (answer_start_image) {
		return answer_start_image;
	}
	/* what the stub asks: the ram disk's size, then the ram disk itself */
	CHECK(installed_load_file2 != NULL, "no LoadFile2 protocol was installed for the stub");
	CHECK(installed_load_file2->load_file(installed_load_file2, installed_path, 0, &size, NULL) == EFI_BUFFER_TOO_SMALL,
	    "asked for its size, LoadFile2 did not say EFI_BUFFER_TOO_SMALL");
	initrd_asked = size;
	initrd_fetched = malloc(size);
	CHECK(initrd_fetched != NULL, "the test has no memory");
	CHECK(installed_load_file2->load_file(installed_load_file2, installed_path, 0, &size, (void *)initrd_fetched) == 0,
	    "asked for itself, LoadFile2 did not answer EFI_SUCCESS");
	initrd_fetched_size = size;
	*exit_data_size = 0;
	*exit_data = NULL;
	return 0;
}

static efi_status EFIAPI
unload_image(efi_handle image)
{
	(void)image;
	unloads++;
	return 0;
}

static efi_status EFIAPI
handle_protocol(efi_handle image, const efi_guid *guid, void **iface)
{
	(void)image;
	if (loader_memcmp(guid, &loaded_image_guid, sizeof(*guid)) == 0) {
		*iface = &the_loaded_image;
		return 0;
	}
	return 0x8000000000000003ULL;                   /* EFI_UNSUPPORTED: nothing of that protocol on the handle */
}

static void
print_memory_map(void)
{
	map_said++;
	print("the memory map, as the test's firmware has it\n");
}

#include "src/linux.c"


/* ---- a bundle, as devices/u880/tools/linux-bundle.py makes one ----------------------------------------------------- */

static uint8_t *bundle;
static uint64_t bundle_bytes;

static void
put32(uint8_t *at, uint32_t v)
{
	at[0] = (uint8_t)v, at[1] = (uint8_t)(v >> 8), at[2] = (uint8_t)(v >> 16), at[3] = (uint8_t)(v >> 24);
}

static void
put64(uint8_t *at, uint64_t v)
{
	put32(at, (uint32_t)v);
	put32(at + 4, (uint32_t)(v >> 32));
}

static uint64_t
page_up(uint64_t n)
{
	return (n + 4095) / 4096 * 4096;
}

static void
make_bundle(const uint8_t *kernel, uint64_t kernel_size, const uint8_t *dtb, uint64_t dtb_size, const uint8_t *initrd,
    uint64_t initrd_size, const char *cmdline)
{
	uint64_t at = 4096, n = strlen(cmdline);

	free(bundle);
	bundle = calloc(1, 65536 + kernel_size + dtb_size + initrd_size + n + 4096);
	CHECK(bundle != NULL, "the test has no memory");
	memcpy(bundle, "HAKILNX1", 8);
	put32(bundle + 8, 1);
	put32(bundle + 12, 4096);
	put64(bundle + 0x20, at), put64(bundle + 0x28, kernel_size), loader_memcpy(bundle + at, kernel, kernel_size);
	at = page_up(at + kernel_size);
	put64(bundle + 0x30, at), put64(bundle + 0x38, dtb_size), loader_memcpy(bundle + at, dtb, dtb_size);
	at = page_up(at + dtb_size);
	put64(bundle + 0x40, at), put64(bundle + 0x48, initrd_size), loader_memcpy(bundle + at, initrd, initrd_size);
	at = page_up(at + initrd_size);
	put64(bundle + 0x50, at), put64(bundle + 0x58, n), loader_memcpy(bundle + at, cmdline, n);
	at = page_up(at + n);
	put64(bundle + 0x18, at);
	bundle_bytes = at;
	resident_rd_size = at;
	win_base = (uint64_t)(uintptr_t)bundle - RESIDENT_RD_OFFSET;
	win_size = 1ULL << 30;
}

/* the kernel as an arm64 Image with the EFI stub begins, the device tree as a blob begins, a gzipped ram disk */
static uint8_t kernel[8192], dtb[4096], initrd[8192];

static void
make_pieces(void)
{
	loader_memset(kernel, 0, sizeof(kernel));
	loader_memset(dtb, 0, sizeof(dtb));
	loader_memset(initrd, 0, sizeof(initrd));
	kernel[0] = 'M', kernel[1] = 'Z';
	memcpy(kernel + 56, "ARMd", 4);
	put32(kernel + 0x3c, 0x80);
	memcpy(kernel + 0x80, "PE\0\0", 4);
	put32(kernel + 0x84, 0xaa64);
	put32(kernel + 0x80 + 24, 0x20b);
	put32(kernel + 0x80 + 24 + 68, 10);
	put32(dtb, __builtin_bswap32(0xd00dfeed)), put32(dtb + 4, __builtin_bswap32(4096));
	initrd[0] = 0x1f, initrd[1] = 0x8b;
}

static void
usual_bundle(void)
{
	make_pieces();
	make_bundle(kernel, sizeof(kernel), dtb, sizeof(dtb), initrd, sizeof(initrd), "loglevel=6 console=tty0");
}

static char options_text[4096];

static const char *
options_as_text(void)
{
	unsigned n = 0;

	for (; the_options && the_options[n] && n < sizeof(options_text) - 1; n++) {
		options_text[n] = (char)the_options[n];
	}
	options_text[n] = 0;
	return options_text;
}

/* ---- the scenarios ------------------------------------------------------------------------------------------------ */

static void
a_whole_bundle(void)
{
	usual_bundle();
	CHECK(linux_bundle_look() == 1, "a whole bundle was not recognised");
	CHECK(linux_boot.startable && linux_boot.kernel == bundle + 4096 && linux_boot.kernel_size == sizeof(kernel), "the kernel is not where it is");
	CHECK(linux_boot.dtb == bundle + page_up(4096 + sizeof(kernel)) && linux_boot.dtb_size == sizeof(dtb), "the device tree is not where it is");
	CHECK(linux_boot.initrd == bundle + page_up(4096 + sizeof(kernel) + sizeof(dtb)) + 0 && linux_boot.initrd_size == sizeof(initrd),
	    "the ram disk is not where it is (%p)", (void *)(uintptr_t)linux_boot.initrd);
	CHECK(strcmp(linux_boot.cmdline, "loglevel=6 console=tty0") == 0, "the command line read as '%s'", linux_boot.cmdline);
	CHECK(strstr(said, "a bundle of version 1, 28672 bytes of the 28672 read") && strstr(said, "the ram disk is gzip") &&
	    strstr(said, "the command line (23 bytes): loglevel=6 console=tty0"), "what was said of it: '%s'", said);
	said[0] = 0, reply_code[0] = 0;
	linux_command("oem linux");
	CHECK(strcmp(reply_code, "OKAY") == 0 && strstr(said, "linux: ready\n") != NULL && strstr(said, "the hypervisor's watchdog is armed") != NULL,
	    "looking at it: '%s' answered '%s'", said, reply_code);
	CHECK(map_said == 1 && loads == 0, "looking started something");
	wdt_armed = 0;
	said[0] = 0;
	linux_command("oem linux");
	CHECK(strstr(said, "is not armed") != NULL && strstr(said, "linux: ready") != NULL, "without the watchdog: '%s'", said);
	wdt_armed = 1;
}

static void
damaged_bundles(void)
{
	static const struct { const char *name, *said; void (*break_it)(void); } breaks[] = {
		{ "nothing read", "nothing in the resident area", NULL },
		{ "no magic", "no Linux bundle", NULL },
		{ "another version", "not a bundle this loader reads", NULL },
		{ "larger than what was read", "not a bundle this loader reads", NULL },
		{ "the kernel a page off", "the kernel is not where it should be", NULL },
		{ "the kernel over the device tree", "not where it should be", NULL },
		{ "no MZ", "not the arm64 Image", NULL },
		{ "an x86 PE header", "PE header is not an arm64 EFI application's", NULL },
		{ "the device tree no blob", "not a device tree blob", NULL },
		{ "the device tree larger than its page", "not a device tree blob", NULL },
		{ "the ram disk of no known form", "in no form the kernel unpacks", NULL },
		{ "the command line not text", "not plain text", NULL },
		{ "the command line too long", "too long", NULL },
	};
	static char long_line[4200];

	for (unsigned b = 0; b < sizeof(breaks) / sizeof(breaks[0]); b++) {
		uint64_t read;

		usual_bundle();
		read = resident_rd_size;
		switch (b) {
		case 0: resident_rd_size = 0; break;
		case 1: bundle[3] = 'X'; break;
		case 2: put32(bundle + 8, 2); break;
		case 3: put64(bundle + 0x18, read + 4096); break;
		case 4: put64(bundle + 0x20, 4097); break;
		case 5: put64(bundle + 0x28, sizeof(kernel) + 4096); break;
		case 6: bundle[4096] = 'X'; break;
		case 7: put32(bundle + 4096 + 0x84, 0x14c); break;
		case 8: bundle[page_up(4096 + sizeof(kernel))] ^= 1; break;
		case 9: put32(bundle + page_up(4096 + sizeof(kernel)) + 4, __builtin_bswap32(8192)); break;
		case 10: bundle[page_up(4096 + sizeof(kernel) + sizeof(dtb))] ^= 1; break;
		case 11: bundle[page_up(4096 + sizeof(kernel) + sizeof(dtb) + sizeof(initrd)) + 3] = 1; break;
		default:
			loader_memset(long_line, 'a', sizeof(long_line) - 1), long_line[sizeof(long_line) - 1] = 0;
			make_bundle(kernel, sizeof(kernel), dtb, sizeof(dtb), initrd, sizeof(initrd), long_line);
			break;
		}
		said[0] = 0;
		CHECK(linux_bundle_look() == 0 && linux_boot.startable == 0, "%s: taken for a bundle", breaks[b].name);
		CHECK(strstr(said, breaks[b].said) != NULL, "%s: said '%s', not '%s'", breaks[b].name, said, breaks[b].said);
	}
	resident_rd_size = 0;
	said[0] = 0;
	CHECK(linux_bundle_look() == 0, "with nothing read, a bundle");
}

static void
started(void)
{
	usual_bundle();
	linux_command("oem linux go 300");
	CHECK(strcmp(reply_code, "OKAY") == 0 && loads == 1 && starts == 1 && unloads == 1, "'%s': %u loads, %u starts, %u unloads",
	    reply_code, loads, starts, unloads);
	CHECK(loaded_from == linux_boot.kernel && loaded_size == linux_boot.kernel_size, "LoadImage was not given the bundle's kernel");
	CHECK(loader_memcmp(&installed_table_guid, &device_tree_guid, sizeof(efi_guid)) == 0 && installed_table == linux_boot.dtb,
	    "the device tree was not made the configuration table");
	CHECK(installed_path != NULL && installed_path->type == 4 && installed_path->subtype == 10 &&
	    loader_memcmp((const uint8_t *)installed_path + 4, &initrd_media_guid, 16) == 0,
	    "the ram disk's device path is not the vendor node the stub asks for");
	CHECK(initrd_asked == sizeof(initrd) && initrd_fetched_size == sizeof(initrd) &&
	    loader_memcmp(initrd_fetched, linux_boot.initrd, sizeof(initrd)) == 0, "the stub was not given the bundle's ram disk");
	CHECK(the_options != NULL && strcmp(options_as_text(), "loglevel=6 console=tty0 hakios_secs=300") == 0 &&
	    the_options_size == (strlen("loglevel=6 console=tty0 hakios_secs=300") + 1) * 2, "the load options: '%s', %llu bytes",
	    the_options ? options_as_text() : "(none)", (unsigned long long)the_options_size);
	CHECK(wdt_ms_n == 2 && wdt_ms[0] == 65000 && wdt_ms[1] == 30000, "the watchdog: %u times set, %u, %u", wdt_ms_n, wdt_ms[0], wdt_ms[1]);
	CHECK(wdt_sets_at_start == 1, "the watchdog was not set to its longest time before the kernel was started");
	CHECK(strcmp(result, "linux-failed 0 0") == 0, "the result says '%s'", result);
	CHECK(strstr(said, "StartImage returned 0") != NULL, "a start that came back is not said: '%s'", said);
	free((void *)initrd_fetched);
	initrd_fetched = NULL;
}

static void
not_started_without_the_watchdog(void)
{
	usual_bundle();
	wdt_armed = 0;
	linux_command("oem linux go");
	CHECK(strcmp(reply_code, "FAIL") == 0 && loads == 0 && strstr(reply_text, "watchdog is not armed") != NULL,
	    "without the watchdog it was started ('%s')", reply_code);
	CHECK(strstr(said, "no way back but the power key") != NULL, "not said why: '%s'", said);
	linux_command("oem linux go unguarded 30");
	CHECK(loads == 1 && starts == 1 && the_options != NULL &&
	    strcmp(options_as_text(), "loglevel=6 console=tty0 hakios_secs=30") == 0, "'unguarded' did not start it");
	CHECK(wdt_ms_n == 0, "the watchdog was set %u times, disarmed", wdt_ms_n);
	wdt_armed = 1;
	free((void *)initrd_fetched);
	initrd_fetched = NULL;
}

static void
a_start_that_fails(void)
{
	usual_bundle();
	answer_load_image = 0x800000000000000eULL;              /* EFI_NOT_FOUND */
	linux_command("oem linux go");
	CHECK(loads == 1 && starts == 0 && strstr(said, "LoadImage failed (800000000000000e)") != NULL &&
	    strcmp(result, "linux-failed 0 800000000000000e") == 0, "'%s': '%s'", result, said);
	CHECK(wdt_ms_n == 2 && wdt_ms[1] == 30000, "after a start that failed the watchdog stays at %u ms", wdt_ms[wdt_ms_n - 1]);
	CHECK(strcmp(reply_code, "OKAY") == 0, "the host was not told the kernel was started before it was tried");
	answer_load_image = 0, answer_start_image = 0x8000000000000003ULL;
	linux_command("oem linux go");
	CHECK(starts == 1 && unloads == 1 && strstr(said, "StartImage returned 8000000000000003") != NULL, "a start refused: '%s'", said);
	CHECK(strcmp(result, "linux-failed 0 8000000000000003") == 0, "the result says '%s'", result);
	CHECK(the_con_out.output_string == the_output_string, "the firmware's console was not given back after the stub: %p",
	    (void *)(uintptr_t)the_con_out.output_string);
	answer_start_image = 0, answer_install_table = 0x8000000000000005ULL;
	linux_command("oem linux go");
	CHECK(loads == 2 && strcmp(reply_code, "FAIL") == 0 && strstr(said, "could not be made a configuration table") != NULL,
	    "'%s': '%s'", reply_code, said);
	answer_install_table = 0;
}

static void
the_command_line_forms(void)
{
	usual_bundle();
	linux_command("oem linux go");
	CHECK(starts == 1 && the_options != NULL && strcmp(options_as_text(), "loglevel=6 console=tty0") == 0, "'%s'",
	    the_options ? options_as_text() : "(none)");
	free((void *)initrd_fetched);
	initrd_fetched = NULL;
	make_bundle(kernel, sizeof(kernel), dtb, sizeof(dtb), initrd, sizeof(initrd), "");
	linux_command("oem linux go");
	CHECK(starts == 2 && the_options == NULL && the_options_size == 0, "a bundle without a command line had '%s' given",
	    the_options ? options_as_text() : "(none)");
	free((void *)initrd_fetched);
	initrd_fetched = NULL;
	linux_command("oem linux go abc");
	CHECK(starts == 2 && strcmp(reply_code, "FAIL") == 0, "'abc' for seconds was taken");
	linux_command("oem linux go 99999999");
	CHECK(starts == 2 && strcmp(reply_code, "FAIL") == 0, "99999999 seconds was taken");
	linux_command("oem linux x");
	CHECK(starts == 2 && strcmp(reply_code, "FAIL") == 0, "'oem linux x' was taken");
	linux_command("oem linux go unguarded");
	CHECK(starts == 3 && the_options == NULL && the_options_size == 0, "'unguarded' alone, with no command line of the bundle's: '%s'",
	    the_options ? options_as_text() : "(none)");                   /* (nothing given: the device tree's own boot arguments) */
	free((void *)initrd_fetched);
	initrd_fetched = NULL;
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "a_whole_bundle", a_whole_bundle }, { "damaged_bundles", damaged_bundles }, { "started", started },
		{ "not_started_without_the_watchdog", not_started_without_the_watchdog }, { "a_start_that_fails", a_start_that_fails },
		{ "the_command_line_forms", the_command_line_forms },
	};

	if (argc < 2) {
		for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
			printf("%s\n", scenarios[i].name);
		}
		return 0;
	}
	BS = &services;
	ST = &the_system_table;
	IMAGE = (efi_handle)(uintptr_t)0x9999;                /* the loader's own image handle, as efi_main was given it */
	services.install_protocol_interface = install_protocol_interface;
	services.install_multiple_protocol_interfaces = install_multiple_protocol_interfaces;
	services.uninstall_protocol_interface = uninstall_protocol_interface;
	services.uninstall_multiple_protocol_interfaces = uninstall_multiple_protocol_interfaces;
	services.install_configuration_table = install_configuration_table;
	services.load_image = load_image;
	services.start_image = start_image;
	services.unload_image = unload_image;
	services.handle_protocol = handle_protocol;
	for (unsigned i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (strcmp(argv[1], scenarios[i].name) == 0) {
			said[0] = 0, reply_code[0] = reply_text[0] = result[0] = 0;
			scenarios[i].run();
			fprintf(stderr, "%-34s %s\n", argv[1], failures ? "FAILED" : "ok");
			return failures ? 1 : 0;
		}
	}
	fprintf(stderr, "no scenario %s\n", argv[1]);
	return 2;
}
