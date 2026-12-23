/*
 * The tablet's own files for /fw.
 *
 * An image has what every tablet of a board needs.  What is one tablet's own -- the registry its sensors hub keeps of its
 * chips and their calibration, /mnt/vendor/persist/sensors/, which Android's hub wrote on that tablet and board/fastrpc.c
 * serves the DSP's reads of -- a release cannot carry: it is each tablet's.  So it comes separately, as the launcher of the
 * hakios-u880 repository reads it off the tablet at `put' (launcher/hackios.py): one tar archive, ustar, not compressed, the
 * files at their places under /fw ("sensors/mnt/vendor/persist/sensors/registry/registry/..."), in a pinned file of
 * userdata's (/data/hakios/fw) that the liblp metadata names "hakios_fw" beside the system image and the data volume.
 *
 * board/ufs.c finds that file where it finds the data volume's (boot-arg ufs_var=1) and hands its bytes, whole, to
 * hakios_tablet_fw_take() here, at the kernel's start; the memory is this file's from then, for the run.  A file of /fw
 * asked for through hakios_adsp_fw_file() (board/adsp.c) is the tablet's own first, then the small image's, then the root's;
 * board/fastrpc.c joins the names under sensors/ to its manifest, that the DSP's directories list them.
 *
 * One writer, at the start, before any ask; readers after: no lock.
 *
 * The archive is of no file system: it lies in the kernel's memory.  /dev/hakios-tablet-fw gives it to read whole (2026-12-23), for
 * a program of ours that takes out of it what the system has no place of its own for -- the user's applications, which the
 * launcher puts under apps/ (darwin/userland/apps.m) --.
 */
#include <kern/kalloc.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>
#include <sys/board/audio.h>
#include <sys/conf.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/uio.h>

struct tablet_file {
	const char *name;              /* under /fw: "sensors/..." */
	const uint8_t *data;           /* where it lies in the archive */
	uint64_t size;
};

static const uint8_t *archive;
static uint64_t archive_bytes;
static struct tablet_file *files;
static uint32_t file_count;

#define BLOCK           512u    /* a tar block: a header, and what a file's bytes are counted in */
#define TABLET_FILES_MAX 8192u

static bool
block_zero(const uint8_t *b)
{
	for (uint32_t i = 0; i < BLOCK; i += 8) {
		if (*(const uint64_t *)(b + i) != 0) {
			return false;
		}
	}
	return true;
}

static uint64_t
octal(const uint8_t *p, uint32_t n)
{
	uint64_t v = 0;

	for (uint32_t i = 0; i < n && p[i] >= '0' && p[i] <= '7'; i++) {
		v = v * 8 + (p[i] - '0');
	}
	return v;
}

/* A header's field (NUL- or blank-ended): how many bytes it holds */
static uint32_t
field(const uint8_t *p, uint32_t n)
{
	uint32_t i = 0;

	while (i < n && p[i] != 0 && p[i] != ' ') {
		i++;
	}
	return i;
}

/* The header's name, "prefix/name" as ustar has it, into OUT: its length, or 0 where it is none or does not fit */
static uint32_t
header_name(const uint8_t *h, char *out, size_t room)
{
	uint32_t n = field(h, 100), p = 0;

	if (memcmp(h + 257, "ustar", 5) == 0) {
		p = field(h + 345, 155);
	}
	if (n == 0 || (p != 0 ? p + 1 : 0) + n >= room) {
		return 0;
	}
	if (p != 0) {
		memcpy(out, h + 345, p);
		out[p] = '/';
	}
	memcpy(out + (p != 0 ? p + 1 : 0), h, n);
	out[(p != 0 ? p + 1 : 0) + n] = 0;
	return (p != 0 ? p + 1 : 0) + n;
}

/* Under /fw, and up to no path of the image's: no leading slash, no ".." of a component */
static bool
name_ok(const char *name)
{
	size_t n = strlen(name);

	if (n == 0 || name[0] == '/' || name[n - 1] == '/') {
		return false;
	}
	for (size_t i = 0; i + 1 < n; i++) {
		if (name[i] == '.' && name[i + 1] == '.' && (i == 0 || name[i - 1] == '/') && (i + 2 == n || name[i + 2] == '/')) {
			return false;
		}
	}
	return true;
}

void
hakios_tablet_fw_take(const uint8_t *data, uint64_t size)
{
	uint8_t *bytes = __DECONST(uint8_t *, data);
	uint64_t at = 0, whole = 0;
	uint32_t n = 0;

	if (files != NULL) {
		return;                 /* taken once: a second archive is not looked at */
	}
	files = kalloc_data((uint64_t)TABLET_FILES_MAX * sizeof(*files), Z_WAITOK | Z_ZERO);
	if (files == NULL) {
		printf("tablet_fw: no memory for the tablet's own files: none\n");
		kfree_data(bytes, size);
		return;
	}
	while (at + BLOCK <= size) {
		const uint8_t *h = data + at;
		char name[320], *named_copy;
		uint64_t len = octal(h + 124, 12);
		uint32_t named;

		if (block_zero(h)) {
			break;              /* the end of the archive: zero blocks from here to the file's end */
		}
		if (len > size - at - BLOCK) {
			printf("tablet_fw: the archive's file at %llu is longer than the archive: the rest is not looked at\n",
			    (unsigned long long)at);
			break;
		}
		named = header_name(h, name, sizeof(name));
		/* (the user's applications ride under apps/ since 2026-12-23, for /dev/hakios-tablet-fw and the program that takes them into
		 * the system: no file of /fw, not indexed here, however many an application's bundle holds) */
		if ((h[156] == '0' || h[156] == 0) && named != 0 && name_ok(name) && strncmp(name, "apps/", 5) != 0 &&
		    n < TABLET_FILES_MAX && len != 0) {
			named_copy = kalloc_data(named + 1, Z_WAITOK);
			if (named_copy == NULL) {
				break;
			}
			memcpy(named_copy, name, named + 1);
			files[n].name = named_copy;
			files[n].data = data + at + BLOCK;
			files[n].size = len;
			whole += len;
			n++;
		}
		at += BLOCK + (len + BLOCK - 1) / BLOCK * BLOCK;
	}
	if (n == 0) {
		printf("tablet_fw: the tablet's own files (%llu bytes) hold no file: none\n", (unsigned long long)size);
		kfree_data(files, (uint64_t)TABLET_FILES_MAX * sizeof(*files));
		files = NULL;
		kfree_data(bytes, size);
		return;
	}
	archive = data;
	archive_bytes = size;
	file_count = n;
	printf("tablet_fw: %u files of the tablet's own, %llu bytes in all, in an archive of %llu bytes (hakios_fw in the metadata): "
	    "the first \"%s\"\n", n, (unsigned long long)whole, (unsigned long long)size, files[0].name);
}

/* ---- the archive as a device ----------------------------------------------------------------------------------------- */

static int
archive_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	return 0;
}

/* The archive from where it is asked for to its end; nothing (the end at once) where none was taken */
static int
archive_read(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	off_t at = uio_offset(uio);
	off_t left = archive != NULL && at < (off_t)archive_bytes ? (off_t)archive_bytes - at : 0;

	if (left == 0 || uio_resid(uio) <= 0) {
		return 0;
	}
	return uiomove((char *)archive + at, (size_t)(uio_resid(uio) < left ? uio_resid(uio) : left), uio);
}

static const struct cdevsw archive_cdevsw = {
	.d_open = archive_open, .d_close = archive_open, .d_read = archive_read, .d_write = eno_rdwrt,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/* /dev/hakios-tablet-fw: the archive to read, whoever asks (a program of ours takes the user's applications out of it) */
void
hakios_tablet_fw_serve(void)
{
	int major = cdevsw_add(-1, &archive_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0444, "hakios-tablet-fw") == NULL) {
		printf("tablet_fw: /dev/hakios-tablet-fw cannot be made\n");
	}
}

const uint8_t *
hakios_tablet_fw_file(const char *name, uint64_t *size)
{
	for (uint32_t i = 0; i < file_count; i++) {
		if (strcmp(files[i].name, name) == 0) {
			uint8_t *copy = kalloc_data(files[i].size, Z_WAITOK);

			if (copy == NULL) {
				return NULL;
			}
			memcpy(copy, files[i].data, files[i].size);
			*size = files[i].size;
			return copy;
		}
	}
	return NULL;
}

const char *
hakios_tablet_fw_name(uint32_t i)
{
	return i < file_count ? files[i].name : NULL;
}
