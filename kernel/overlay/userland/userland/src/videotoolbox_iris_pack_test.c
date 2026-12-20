/*
 * The packing of dav1d's pictures into pixel buffers, tried on the host (2026-12-20, the Alldocube U880): an AV1 film in an IVF is decoded
 * by dav1d (built for the host: the script beside this file says how), each picture is packed by videotoolbox_iris_pack.h into a buffer
 * with rows of their own stride (as a pixel buffer's are), and the bytes are compared with what ffmpeg decodes the same film to -- NV12 of
 * eight bits, or P010 of ten --, picture by picture, byte by byte; the bytes past a row's end must stay what they were (the picture's
 * packing touches no more than the row's).
 *
 * The decoder is used as the plug-in uses it (videotoolbox_iris_sw.inc): a sample is given under its number (Dav1dData.m.timestamp), one
 * picture is asked for after each giving, and at the end what the threads hold is taken out. Each picture's number (Dav1dPicture
 * m.timestamp: dav1d's is the number of the sample that shows it) is where it is compared: the picture of the number t with the
 * reference's picture t - 1, whatever the order the pictures come out in. A picture of a number that is no sample's, or that came
 * before, is said.
 *
 * The sums and CRCs of the film's file of what is to be (mk-iris-film-vpx.py's: IRSF) are made of the packed pictures too -- as vtcheck's
 * of the pixel buffers on the tablet: the sum of the light's bytes, the CRCs of the light's and of the colour's rows --, and compared
 * with the record of the picture's place; and each sample is compared with the access unit of its place in that file -- that the
 * film in the container (an MP4's samples, as vtcheck gives them on the tablet) is the film of the file.
 *
 *   videotoolbox_iris_pack_test FILM.ivf REFERENCE.raw nv12|p010le [THREADS] [EXPECTED.bin]
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

#include <dav1d/dav1d.h>

#include "videotoolbox_iris_pack.h"

/* one record of IRSF, by the picture's place in the display order */
struct expected {
	unsigned long long sum;
	uint32_t light, colour;
	const unsigned char *bytes;         /* its access unit, as the file has it */
	uint32_t length;
};

struct test {
	const unsigned char *ref;
	const struct expected *table;
	unsigned char *buf, *chroma, *seen;
	int64_t *tags;
	int w, h, cw, ch, ten, ref_frames, table_places;
	size_t row, crow, frame_bytes;
	ptrdiff_t ys, uvs;
	int got, bad, wrong_format, tag_bad, touched, expected_checked, expected_bad, payload_bad;
};

static uint32_t
le32(const unsigned char *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static unsigned char *
read_file(const char *path, size_t *out_len)
{
	FILE *f = fopen(path, "rb");
	unsigned char *data;
	long len;

	if (f == NULL || fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
		fprintf(stderr, "%s: not read\n", path);
		exit(2);
	}
	data = malloc((size_t)len + 1u);
	if (data == NULL || fread(data, 1, (size_t)len, f) != (size_t)len) {
		fprintf(stderr, "%s: not read whole\n", path);
		exit(2);
	}
	fclose(f);
	*out_len = (size_t)len;
	data[len] = 0;
	return data;
}

static uint32_t
crc_of(const unsigned char *p, size_t n)
{
	return (uint32_t)crc32(crc32(0, Z_NULL, 0), p, (uInt)n) & 0xffffffffu;
}

/* One picture of dav1d's: packed, and compared. */
static void
check_picture(struct test *t, const Dav1dPicture *p)
{
	const int two = p->p.bpc > 8, right_shift = p->p.bpc >= 12 ? 2 : 0;
	const int layout = (int)p->p.layout;
	const int hstep = layout == DAV1D_PIXEL_LAYOUT_I444 || layout == DAV1D_PIXEL_LAYOUT_I422 ? 2 : 1;
	const int vstep = layout == DAV1D_PIXEL_LAYOUT_I444 ? 2 : 1;
	const int has_uv = layout != DAV1D_PIXEL_LAYOUT_I400 && p->data[1] != NULL && p->data[2] != NULL;
	const int64_t tag = p->m.timestamp;
	const int place = tag > 0 && tag <= t->ref_frames ? (int)tag - 1 : -1;
	int differs = 0;

	if (t->got < t->ref_frames) {
		t->tags[t->got] = tag;
	}
	if (p->p.w != t->w || p->p.h != t->h || two != t->ten ||
	    (layout != DAV1D_PIXEL_LAYOUT_I420 && layout != DAV1D_PIXEL_LAYOUT_I400)) {
		if (t->wrong_format++ < 4) {
			fprintf(stderr, "the picture %d out: %d x %d, layout %d, %d bits: not the film's %d x %d of %d bits\n", t->got, p->p.w,
			    p->p.h, layout, p->p.bpc, t->w, t->h, t->ten ? 10 : 8);
		}
		t->got++;
		return;
	}
	/* the sentinel first: what is not the picture's stays so */
	memset(t->buf, 0xA5, (size_t)(t->ys * t->h + t->uvs * t->ch));
	if (!two) {
		iris_pack_luma_8(p->data[0], p->stride[0], t->buf, t->ys, t->w, t->h);
		iris_pack_chroma_8(has_uv ? p->data[1] : NULL, has_uv ? p->data[2] : NULL, p->stride[1], hstep, vstep, t->buf + t->ys * t->h,
		    t->uvs, t->cw, t->ch);
	} else {
		iris_pack_luma_16(p->data[0], p->stride[0] / 2, (uint16_t *)t->buf, t->ys, t->w, t->h, right_shift);
		iris_pack_chroma_16(has_uv ? p->data[1] : NULL, has_uv ? p->data[2] : NULL, p->stride[1] / 2, hstep, vstep,
		    (uint16_t *)(t->buf + t->ys * t->h), t->uvs, t->cw, t->ch, right_shift);
	}
	for (ptrdiff_t o = (ptrdiff_t)t->row; o < t->ys; o++) {
		for (int y = 0; y < t->h; y++) {
			if (t->buf[(ptrdiff_t)y * t->ys + o] != 0xA5) {
				t->touched++;
				o = t->ys;
				break;
			}
		}
	}
	for (ptrdiff_t o = (ptrdiff_t)t->crow; o < t->uvs; o++) {
		for (int y = 0; y < t->ch; y++) {
			if (t->buf[t->ys * t->h + (ptrdiff_t)y * t->uvs + o] != 0xA5) {
				t->touched++;
				o = t->uvs;
				break;
			}
		}
	}
	if (place < 0 || t->seen[place]) {
		if (t->tag_bad++ < 4) {
			fprintf(stderr, "the picture %d out is of the number %lld: %s\n", t->got, (long long)tag,
			    place < 0 ? "no sample's" : "a number that came before");
		}
		t->got++;
		return;
	}
	t->seen[place] = 1;
	/* against the reference's picture of the same place */
	for (int y = 0; y < t->h; y++) {
		if (memcmp(t->buf + (ptrdiff_t)y * t->ys, t->ref + (size_t)place * t->frame_bytes + (size_t)y * t->row, t->row) != 0) {
			differs++;
		}
	}
	for (int y = 0; y < t->ch; y++) {
		memcpy(t->chroma + (ptrdiff_t)y * t->crow, t->buf + t->ys * t->h + (ptrdiff_t)y * t->uvs, t->crow);
		if (memcmp(t->chroma + (ptrdiff_t)y * t->crow, t->ref + (size_t)place * t->frame_bytes + (size_t)t->h * t->row + (size_t)y * t->crow,
		    t->crow) != 0) {
			differs++;
		}
	}
	if (differs != 0) {
		t->bad++;
		if (t->bad < 4) {
			fprintf(stderr, "the picture of the number %lld differs from the reference's in %d rows\n", (long long)tag, differs);
		}
	}
	/* the film's file of what is to be: the light's sum, the CRCs of the light's rows and of the colour's */
	if (t->table != NULL && place < t->table_places) {
		unsigned long long sum = 0;
		uLong light_crc = crc32(0, Z_NULL, 0);
		uint32_t colour_crc;

		for (int y = 0; y < t->h; y++) {
			const unsigned char *r = t->buf + (ptrdiff_t)y * t->ys;

			for (size_t x = 0; x < t->row; x++) {
				sum += r[x];
			}
			light_crc = crc32(light_crc, r, (uInt)t->row);
		}
		colour_crc = crc_of(t->chroma, t->crow * (size_t)t->ch);
		t->expected_checked++;
		if (sum != t->table[place].sum || (uint32_t)light_crc != t->table[place].light || colour_crc != t->table[place].colour) {
			t->expected_bad++;
			if (t->expected_bad < 4) {
				fprintf(stderr, "the picture of the number %lld against the film's file: sum %llu (%llu), crc %08x (%08x), %08x (%08x)\n",
				    (long long)tag, sum, t->table[place].sum, (uint32_t)light_crc, t->table[place].light, colour_crc,
				    t->table[place].colour);
			}
		}
	}
	if (t->got < 3 || differs != 0) {
		printf("   the picture %d out, of the number %lld: %s\n", t->got, (long long)tag, differs != 0 ? "NOT as the reference's" : "as the reference's");
	}
	t->got++;
}

int
main(int argc, char **argv)
{
	if (argc < 4 || (strcmp(argv[3], "nv12") != 0 && strcmp(argv[3], "p010le") != 0)) {
		fprintf(stderr, "usage: videotoolbox_iris_pack_test FILM.ivf REFERENCE.raw nv12|p010le [THREADS] [EXPECTED.bin]\n");
		return 2;
	}
	const int threads = argc > 4 ? atoi(argv[4]) : 1;
	size_t ivf_len = 0, ref_len = 0, exp_len = 0;
	unsigned char *ivf = read_file(argv[1], &ivf_len), *ref = read_file(argv[2], &ref_len);
	unsigned char *exp = argc > 5 ? read_file(argv[5], &exp_len) : NULL;

	if (ivf_len < 32 || memcmp(ivf, "DKIF", 4) != 0 || memcmp(ivf + 8, "AV01", 4) != 0) {
		fprintf(stderr, "%s: not an AV1 IVF\n", argv[1]);
		return 2;
	}
	struct test t;

	memset(&t, 0, sizeof(t));
	t.w = ivf[12] | ivf[13] << 8;
	t.h = ivf[14] | ivf[15] << 8;
	t.cw = (t.w + 1) >> 1;
	t.ch = (t.h + 1) >> 1;
	t.ten = strcmp(argv[3], "p010le") == 0;
	t.ref = ref;
	{
		const size_t sample = t.ten ? 2u : 1u;

		t.row = (size_t)t.w * sample;
		t.crow = (size_t)t.cw * 2u * sample;
		t.frame_bytes = t.row * (size_t)t.h + t.crow * (size_t)t.ch;
	}
	t.ref_frames = t.frame_bytes != 0 && ref_len >= t.frame_bytes ? (int)(ref_len / t.frame_bytes) : 0;

	/* the film's file of what is to be: "IRSF", seven words (its version, the film's number, the width, the height, the pictures, the
	 * rate, the depth), then each picture's (sum, the light's CRC, the colour's CRC, its place, its length) and its bytes */
	struct expected *table = NULL;

	if (exp != NULL) {
		if (exp_len < 32 || memcmp(exp, "IRSF", 4) != 0) {
			fprintf(stderr, "%s: not an IRSF file: not compared\n", argv[5]);
		} else {
			size_t at = 32;

			(void)le32(exp + 4);
			(void)le32(exp + 8);
			t.table_places = (int)le32(exp + 20);
			if (t.table_places <= 0 || (size_t)t.table_places > exp_len / 24u) {
				fprintf(stderr, "%s: %d pictures it cannot hold\n", argv[5], t.table_places);
				return 2;
			}
			table = calloc((size_t)t.table_places, sizeof(*table));
			for (int i = 0; i < t.table_places; i++) {
				unsigned long long sum = 0;
				uint32_t place, length;

				if (at + 24 > exp_len) {
					fprintf(stderr, "%s: not whole at the record %d\n", argv[5], i);
					return 2;
				}
				for (int b = 0; b < 8; b++) {
					sum |= (unsigned long long)exp[at + b] << (8 * b);
				}
				place = le32(exp + at + 16);
				length = le32(exp + at + 20);
				if (place >= (uint32_t)t.table_places || at + 24 + length > exp_len) {
					fprintf(stderr, "%s: the record %d's place %u or length %u is not the file's\n", argv[5], i, place, length);
					return 2;
				}
				table[place].sum = sum;
				table[place].light = le32(exp + at + 8);
				table[place].colour = le32(exp + at + 12);
				table[place].bytes = exp + at + 24;
				table[place].length = length;
				at += 24 + length;
			}
			t.table = table;
		}
	}
	printf("%s: %d x %d, %s, the reference %d pictures%s; dav1d %s, %d thread%s\n", argv[1], t.w, t.h, t.ten ? "P010" : "NV12",
	    t.ref_frames, t.table != NULL ? " and their file of what is to be" : "", dav1d_version(), threads, threads == 1 ? "" : "s");

	Dav1dSettings settings;
	Dav1dContext *ctx = NULL;
	Dav1dData data;
	Dav1dPicture p;
	int res, sent = 0, errors = 0;
	struct timespec t0, t1;

	memset(&settings, 0, sizeof(settings));
	dav1d_default_settings(&settings);
	settings.n_threads = threads;
	settings.logger.callback = NULL;
	res = dav1d_open(&ctx, &settings);
	if (res < 0 || ctx == NULL) {
		fprintf(stderr, "dav1d_open: %d\n", res);
		return 2;
	}

	/* the buffer of a picture: rows of a stride of their own (as long as makes sixty-four bytes, or more) */
	t.ys = ((ptrdiff_t)t.row + 63) & ~(ptrdiff_t)63;
	t.uvs = ((ptrdiff_t)t.crow + 63) & ~(ptrdiff_t)63;
	t.buf = malloc((size_t)(t.ys * t.h + t.uvs * t.ch));
	t.chroma = malloc(t.crow * (size_t)t.ch);
	t.seen = calloc(t.ref_frames > 0 ? (size_t)t.ref_frames : 1u, 1u);
	t.tags = malloc(sizeof(int64_t) * (size_t)(t.ref_frames > 0 ? t.ref_frames : 1u));
	if (t.buf == NULL || t.chroma == NULL || t.seen == NULL || t.tags == NULL) {
		fprintf(stderr, "not enough memory\n");
		return 2;
	}
	memset(&data, 0, sizeof(data));

	size_t at = 32;

	clock_gettime(CLOCK_MONOTONIC, &t0);
	/* as the plug-in does: a sample given under its number, a picture asked for once; a sample the decoder does not take yet (EAGAIN: it
	 * holds the one before still) is given again after the ask */
	while (1) {
		if (data.data == NULL) {
			size_t size;
			unsigned char *bytes;

			if (at + 12 > ivf_len) {
				break;
			}
			size = (size_t)(ivf[at] | ivf[at + 1] << 8 | ivf[at + 2] << 16 | (unsigned)ivf[at + 3] << 24);
			at += 12;
			if (at + size > ivf_len) {
				break;
			}
			bytes = dav1d_data_create(&data, size);
			if (bytes == NULL) {
				fprintf(stderr, "dav1d_data_create\n");
				return 2;
			}
			memcpy(bytes, ivf + at, size);
			at += size;
			data.m.timestamp = ++sent;      /* the tag: the sample's number */
			if (t.table != NULL && sent <= t.table_places) {
				const struct expected *e = &t.table[sent - 1];

				if (e->length != size || memcmp(bytes, e->bytes, size) != 0) {
					if (t.payload_bad++ < 4) {
						fprintf(stderr, "the sample %d is not the access unit of the place %d in the film's file (%zu bytes against %u)\n",
						    sent, sent - 1, size, e->length);
					}
				}
			}
		}
		res = dav1d_send_data(ctx, &data);
		if (res < 0 && res != -EAGAIN) {
			if (errors++ < 4) {
				fprintf(stderr, "dav1d_send_data: %d (%s) at the sample %d\n", res, strerror(-res), sent);
			}
			dav1d_data_unref(&data);
		}
		memset(&p, 0, sizeof(p));
		res = dav1d_get_picture(ctx, &p);
		if (res == 0) {
			check_picture(&t, &p);
			dav1d_picture_unref(&p);
		} else if (res != -EAGAIN) {
			if (errors++ < 4) {
				fprintf(stderr, "dav1d_get_picture: %d (%s) after the sample %d\n", res, strerror(-res), sent);
			}
		}
	}
	/* the end, as the plug-in's finish: what the threads hold is taken out */
	for (;;) {
		memset(&p, 0, sizeof(p));
		res = dav1d_get_picture(ctx, &p);
		if (res != 0) {
			break;
		}
		check_picture(&t, &p);
		dav1d_picture_unref(&p);
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	dav1d_close(&ctx);

	const double ms = ((double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6);

	printf("%d samples given, %d pictures out (%.1f ms a sample); against the reference: %d differ, %d of another format, %d of a number "
	       "that is no sample's own, the bytes past the rows' ends touched %d times; the film's file: %d pictures checked, %d wrong, %d samples "
	       "not its access units; dav1d's errors: %d\n",
	    sent, t.got, sent != 0 ? ms / sent : 0.0, t.bad, t.wrong_format, t.tag_bad, t.touched, t.expected_checked, t.expected_bad, t.payload_bad,
	    errors);
	if (t.got > 1 && t.got <= 64) {
		int inorder = 1;

		for (int i = 0; i < t.got && i < t.ref_frames; i++) {
			if (t.tags[i] != i + 1) {
				inorder = 0;
			}
		}
		if (!inorder) {
			printf("   the pictures' numbers as they came out:");
			for (int i = 0; i < t.got && i < t.ref_frames; i++) {
				printf(" %lld", (long long)t.tags[i]);
			}
			printf("\n");
		}
	}
	const int ok = sent != 0 && t.ref_frames != 0 && t.got == t.ref_frames && t.bad == 0 && t.wrong_format == 0 && t.tag_bad == 0 &&
	    t.touched == 0 && errors == 0 &&
	    (t.table == NULL || (t.expected_checked == t.ref_frames && t.expected_bad == 0 && t.payload_bad == 0 && sent == t.table_places));
	printf("%s\n", ok ? "THE PACKING IS AS FFMPEG'S" : "NOT AS IT IS TO BE");
	free(t.buf);
	free(t.chroma);
	free(t.seen);
	free(t.tags);
	free(table);
	free(ivf);
	free(ref);
	free(exp);
	return ok ? 0 : 1;
}
