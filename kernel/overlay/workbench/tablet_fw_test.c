/*
 * The tablet's own files for /fw, read from their archive (drivers/board/tablet_fw.c): the archive the launcher makes of
 * what it reads off the tablet (launcher/hackios.py of the hakios-u880 repository, fw_archive: Python's tarfile, ustar, the
 * files under "sensors/" in order, zeros to a whole block), as the kernel reads it; and what is refused of an archive made
 * otherwise: a name that climbs out of /fw, a file longer than the archive, a second archive.  The headers are made here as
 * tarfile makes them -- and as ustar splits a name longer than its field at a slash --, that what is checked is the reading
 * against the format as written, not as remembered.
 *
 *   tablet_fw_test SCENARIO
 */
#include "fakekernel.h"

#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wformat"
#include "board/tablet_fw.c"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
	fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static uint8_t tar[64 * 1024];
static size_t tar_bytes;

/* One entry at the end of the archive: a header as tarfile writes it (mode 0644, no owner, no time) and the file's bytes in
 * whole blocks; a directory has none.  A name longer than its field is split at a slash, as ustar has it: the longest prefix
 * that fits with what follows it. */
static void
entry(const char *name, char type, const void *data, size_t size)
{
	uint8_t *h = tar + tar_bytes;
	const char *split = NULL;
	char field[13];

	memset(h, 0, 512);
	if (strlen(name) > 100) {
		for (const char *p = name; (p = strchr(p, '/')) != NULL; p++) {
			if (p - name <= 155 && strlen(p + 1) > 0 && strlen(p + 1) <= 100) {
				split = p;
			}
		}
	}
	CHECK(strlen(name) <= 100 || split != NULL, "%s: no split of this name fits ustar", name);
	if (split != NULL) {
		memcpy(h + 345, name, (size_t)(split - name));
		name = split + 1;
	}
	snprintf((char *)h, 101, "%s", name);
	memcpy(h + 100, "0000644\0", 8);
	memcpy(h + 108, "0000000\0", 8);
	memcpy(h + 116, "0000000\0", 8);
	snprintf(field, sizeof(field), "%011zo", size);
	memcpy(h + 124, field, 12);
	memcpy(h + 136, "00000000000\0", 12);
	memset(h + 148, ' ', 8);          /* the checksum: not what is read by */
	h[156] = (uint8_t)type;
	memcpy(h + 257, "ustar\00000", 8);
	tar_bytes += 512;
	if (size != 0) {
		memcpy(tar + tar_bytes, data, size);
	}
	tar_bytes += (size + 511) / 512 * 512;
}

/* the end of an archive, and what a writer pads to a record with */
static void
end(void)
{
	memset(tar + tar_bytes, 0, 2048 + 9 * 512);
	tar_bytes += 2048 + 9 * 512;
}

/* the archive given to the kernel's file as the kernel's own gives it: memory of its own (the file keeps it, or gives it
 * back when it takes nothing) */
static void
take(void)
{
	uint8_t *bytes = malloc(tar_bytes);

	CHECK(bytes != NULL, "no memory for the archive");
	memcpy(bytes, tar, tar_bytes);
	hakios_tablet_fw_take(bytes, tar_bytes);
}

/* the name of the i-th file, or "" */
static const char *
name(uint32_t i)
{
	const char *s = hakios_tablet_fw_name(i);

	return s != NULL ? s : "";
}

/* a file's bytes as a C string, "..." where there is none; freed by the caller */
static char *
text(const char *of, size_t *size)
{
	uint64_t n = 0;
	const uint8_t *data = hakios_tablet_fw_file(of, &n);
	char *out;

	if (data == NULL) {
		return NULL;
	}
	*size = (size_t)n;
	out = malloc(n + 1);
	memcpy(out, data, n);
	out[n] = 0;
	free((void *)data);
	return out;
}

static uint8_t two[600];

/* the launcher's archive: a registry's files under sensors/ in order, one with a name ustar splits, an empty one and a
 * directory (neither a file to serve), a file of two blocks, a file of /fw outside sensors/ */
static void
an_archive(void)
{
	static const char long_it[] = "sensors/mnt/vendor/persist/sensors/registry/registry/"
		"palawan_qrd_lsm6dso_0.json.lsm6dso_0_platform.ois_accel.fac_cal.corr_matrix.json";
	size_t size = 0;
	char *got;

	for (unsigned i = 0; i < sizeof(two); i++) {
		two[i] = (uint8_t)(i * 7);
	}
	entry("sensors/registry/registry/b.json", '0', "{\"a\":1}\n", 8);
	entry(long_it, '0', "calibration", 11);
	entry("sensors/empty", '0', "", 0);
	entry("sensors/registry/", '5', "", 0);
	entry("sensors/two.bin", '0', two, sizeof(two));
	entry("other/firmware.bin", '0', "x", 1);
	end();
	take();
	CHECK(strlen(long_it) > 100, "the long name is %zu long: the split is not tried", strlen(long_it));
	CHECK(strcmp(name(0), "sensors/registry/registry/b.json") == 0, "the first is \"%s\"", name(0));
	CHECK(strcmp(name(1), long_it) == 0, "the second is \"%s\"", name(1));
	CHECK(strcmp(name(2), "sensors/two.bin") == 0 && strcmp(name(3), "other/firmware.bin") == 0, "then \"%s\", \"%s\"", name(2),
	    name(3));
	CHECK(name(4)[0] == 0, "a fifth: \"%s\"", name(4));
	got = text("sensors/registry/registry/b.json", &size);
	CHECK(got != NULL && size == 8 && strcmp(got, "{\"a\":1}\n") == 0, "b.json: %s, %zu bytes", got ? got : "(none)", size);
	free(got);
	got = text(long_it, &size);
	CHECK(got != NULL && size == 11 && strcmp(got, "calibration") == 0, "the long name's file: %s, %zu bytes", got ? got : "(none)",
	    size);
	free(got);
	got = text("sensors/two.bin", &size);
	CHECK(got != NULL && size == sizeof(two) && memcmp(got, two, sizeof(two)) == 0, "two.bin: %zu bytes%s", size,
	    got ? "" : ", none");
	free(got);
	CHECK(text("sensors/empty", &size) == NULL, "an empty file is served: it is none");
	CHECK(text("sensors/missing", &size) == NULL, "a file that is not there is served");
	CHECK(text("/sensors/two.bin", &size) == NULL, "a name with its slash is served: names are as under /fw");
	CHECK(text("sensors", &size) == NULL, "a directory is served as a file");
}

/* names no archive of the launcher's has: out of /fw by "..", by a leading slash, a name that ends with its slash; dots
 * inside a name are a name's -- and every file about them is taken */
static void
names_not_taken(void)
{
	entry("../sensors/x", '0', "x", 1);
	entry("sensors/../../x", '0', "x", 1);
	entry("sensors/..", '0', "x", 1);
	entry("/sensors/x", '0', "x", 1);
	entry("sensors/x/", '0', "x", 1);
	entry("a/..b", '0', "dots", 4);
	entry("sensors/ok", '0', "yes", 3);
	end();
	take();
	CHECK(strcmp(name(0), "a/..b") == 0 && strcmp(name(1), "sensors/ok") == 0, "taken: %s, %s", name(0), name(1));
	CHECK(name(2)[0] == 0, "and a third: %s", name(2));
}

/* a file longer than the rest of the archive: it and what would follow are not looked at; what came before is kept */
static void
cut_short(void)
{
	char octal[13];

	entry("sensors/before", '0', "kept", 4);
	entry("sensors/toolong", '0', "", 0);
	snprintf(octal, sizeof(octal), "%011zo", (size_t)5000);
	memcpy(tar + tar_bytes - 512 + 124, octal, 12);   /* ... of 5000 bytes, the header says */
	memcpy(tar + tar_bytes, two, 512);                /* the writer was cut after one block of them */
	tar_bytes += 512;
	take();
	CHECK(strcmp(name(0), "sensors/before") == 0, "the first is \"%s\"", name(0));
	CHECK(name(1)[0] == 0, "the cut file is taken: \"%s\"", name(1));
}

/* taken once: a second archive changes nothing */
static void
taken_once(void)
{
	entry("sensors/first", '0', "1", 1);
	end();
	take();
	tar_bytes = 0;
	entry("sensors/second", '0', "2", 1);
	end();
	take();
	CHECK(strcmp(name(0), "sensors/first") == 0 && name(1)[0] == 0, "after a second take: \"%s\", \"%s\"", name(0), name(1));
}

/* an archive with no file: nothing is served, and the memory goes back */
static void
none(void)
{
	size_t size = 0;

	entry("sensors/directory/", '5', "", 0);
	entry("sensors/empty", '0', "", 0);
	end();
	take();
	CHECK(name(0)[0] == 0, "a file is served of none: \"%s\"", name(0));
	CHECK(text("sensors/empty", &size) == NULL, "the empty one is served");
}

int
main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } scenarios[] = {
		{ "an_archive", an_archive }, { "names_not_taken", names_not_taken }, { "cut_short", cut_short },
		{ "taken_once", taken_once }, { "none", none },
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
			fprintf(stderr, "%-16s %s\n", argv[1], failures ? "FAILED" : "ok");
			return failures ? 1 : 0;
		}
	}
	fprintf(stderr, "no scenario %s\n", argv[1]);
	return 2;
}
