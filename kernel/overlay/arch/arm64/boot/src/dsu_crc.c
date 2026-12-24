/* Part of the loader (included by loader.c, not compiled alone): the CRC-32 of the image where it lies on the storage ("oem dsu crc"). */
/*
 * The CRC-32 of zlib -- the polynomial 0xedb88320, reflected, started with every bit set and inverted at the end --,
 * as "oem ramdisk crc" gives it of the image in the resident area: of one image the two agree, piece by piece.
 */
static uint32_t crc_table[256];

static void
crc32_start(void)
{
	if (crc_table[1] == 0) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;

			for (int k = 0; k < 8; k++) {
				c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
			}
			crc_table[i] = c;
		}
	}
}

static uint32_t
crc32_more(uint32_t c, const uint8_t *p, uint64_t n)
{
	for (uint64_t i = 0; i < n; i++) {
		c = crc_table[(c ^ p[i]) & 0xff] ^ (c >> 8);
	}
	return c;
}

/* the loader's own buffer: the image is never in memory whole for its checksum */
static uint8_t dsu_crc_buf[8u << 20] __attribute__((aligned(4096)));

typedef void (*crc_give_t)(unsigned piece, uint32_t crc);

/*
 * The hypervisor's watchdog bites 30 s after its last pet (watchdog.c), and the loader pets it where it waits.  An
 * image of 11.5 GB takes the better part of a minute here: the first run of this on the Alldocube U880 (2026-12-24,
 * runs 956 and 957) reset the tablet as it checksummed.  So every read is a pet (of the loader: the host's test has its own).
 */
static void wdt_pet(void);

/*
 * A CRC-32 of each CHUNK bytes of the first SIZE bytes of the DSU image, read where the image lies on the storage,
 * whole blocks at a time into BUF (BUFSIZE bytes), each given to GIVE with its number from 0; the last piece is
 * shorter and is not padded.  0 when every byte was read (nothing, of no bytes), EFI_INVALID_PARAMETER of a chunk
 * of no bytes or a buffer that holds less than a block, the read's error otherwise (after "dsu: crc: ..." in
 * the log).
 */
static efi_status
dsu_crc(efi_block_io *data, uint64_t size, uint8_t *buf, uint64_t bufsize, uint64_t chunk, crc_give_t give)
{
	uint64_t bs = data->media->block_size, got = 0, in_piece = 0;
	uint32_t c = 0xffffffffu;
	unsigned piece = 0;

	if (chunk == 0 || bufsize < bs) {
		return 0x8000000000000002ULL;   /* EFI_INVALID_PARAMETER */
	}
	crc32_start();
	while (got < size) {
		uint64_t n = size - got < bufsize ? size - got : bufsize;
		uint64_t left;                        /* of this read, the image's bytes */
		efi_status st;

		if (size - got > bufsize) {
			n = n / bs * bs;                  /* a full buffer, in whole blocks */
		} else {
			n = (n + bs - 1) / bs * bs;       /* the last read: whole blocks (what the storage holds beyond the image is not hashed) */
		}
		wdt_pet();
		if (EFI_ERROR(st = dsu_read(data, got, n, buf))) {
			print("dsu: crc: not read at %x of %d: %x\n", got, size, (uint64_t)st);
			return st;
		}
		left = size - got < n ? size - got : n;
		for (uint64_t i = 0; i < left;) {
			uint64_t take = left - i < chunk - in_piece ? left - i : chunk - in_piece;

			c = crc32_more(c, buf + i, take);
			i += take, in_piece += take;
			if (in_piece == chunk) {
				give(piece++, ~c);
				c = 0xffffffffu, in_piece = 0;
			}
		}
		got += left;
	}
	if (in_piece != 0) {
		give(piece, ~c);
	}
	return 0;
}
