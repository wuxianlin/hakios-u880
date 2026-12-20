/*
 * The packing of one picture of dav1d's into the two planes of a pixel buffer of VideoToolbox's (2026-12-20, the Alldocube U880):
 * NV12 ('420v': a byte a sample, the chroma's U and V interleaved) or P010 ('xf22': two bytes a sample, the ten bits high, the chroma
 * interleaved). Pure functions of memory, that they may be tried on the host against what ffmpeg makes of the same stream
 * (userland/userland/src/videotoolbox_iris_pack_test.c), and of no framework: included by videotoolbox_iris_sw.inc and by that test.
 *
 * dav1d gives planar pictures: Y, U and V each its own plane, a byte or a word a sample (of ten bits in the low bits of a word, of
 * twelve in those of a word too: put into the ten of P010 with rounding). The places where the buffer has chroma and the picture
 * has more of it (4:2:2, 4:4:4) take the picture's first of each two; a picture of one plane (monochrome) gives chroma of the middle.
 * With NEON a row is packed sixteen samples (eight of two bytes) at a time; the rest, a sample at a time.
 */
#ifndef VIDEOTOOLBOX_IRIS_PACK_H
#define VIDEOTOOLBOX_IRIS_PACK_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

/* The luma plane: w by h samples of the picture's into the buffer's rows. src_stride is in samples; dst_stride in bytes. */
static void
iris_pack_luma_8(const uint8_t *src, ptrdiff_t src_stride, uint8_t *dst, ptrdiff_t dst_stride, int w, int h)
{
	for (int y = 0; y < h; y++, src += src_stride, dst += dst_stride) {
		memcpy(dst, src, (size_t)w);
	}
}

/* right_shift: of twelve-bit pictures, two (to ten); then each sample goes up by six bits */
static void
iris_pack_luma_16(const uint16_t *src, ptrdiff_t src_stride, uint16_t *dst, ptrdiff_t dst_stride, int w, int h, int right_shift)
{
	/* the rounding's addend: nothing of ten bits, two of twelve ((v + 2) >> 2 rounds to ten) */
	const unsigned add = right_shift != 0 ? 1u << (right_shift - 1) : 0u;

	for (int y = 0; y < h; y++, src += src_stride, dst += dst_stride / 2) {
		int x = 0;
#if defined(__ARM_NEON)
		if (right_shift == 0) {
			for (; x + 8 <= w; x += 8) {
				vst1q_u16(dst + x, vshlq_n_u16(vld1q_u16(src + x), 6));
			}
		} else {
			const uint16x8_t half = vdupq_n_u16(2);      /* of twelve bits: (v + 2) >> 2 rounds to ten */

			for (; x + 8 <= w; x += 8) {
				vst1q_u16(dst + x, vshlq_n_u16(vshrq_n_u16(vaddq_u16(vld1q_u16(src + x), half), 2), 6));
			}
		}
#endif
		for (; x < w; x++) {
			dst[x] = (uint16_t)(((src[x] + add) >> right_shift) << 6);
		}
	}
}

/*
 * The chroma plane: cw by ch of the buffer's, from U's and V's planes of the picture's, which have a sample at every (x * hstep,
 * y * vstep) of theirs (4:2:0: 1 and 1; 4:2:2: 2 and 1; 4:4:4: 2 and 2). With planes == NULL, the middle value everywhere.
 */
static void
iris_pack_chroma_8(const uint8_t *plane_u, const uint8_t *plane_v, ptrdiff_t src_stride, int hstep, int vstep,
    uint8_t *dst, ptrdiff_t dst_stride, int cw, int ch)
{
	for (int y = 0; y < ch; y++, dst += dst_stride) {
		const uint8_t *u = plane_u + (ptrdiff_t)y * vstep * src_stride, *v = plane_v + (ptrdiff_t)y * vstep * src_stride;
		int x = 0;
		if (plane_u == NULL || plane_v == NULL) {
			memset(dst, 128, (size_t)cw * 2u);
			continue;
		}
#if defined(__ARM_NEON)
		if (hstep == 1) {
			for (; x + 16 <= cw; x += 16) {
				uint8x16x2_t uv;

				uv.val[0] = vld1q_u8(u + x);
				uv.val[1] = vld1q_u8(v + x);
				vst2q_u8(dst + 2 * x, uv);
			}
		}
#endif
		for (; x < cw; x++) {
			dst[2 * x] = u[(ptrdiff_t)x * hstep];
			dst[2 * x + 1] = v[(ptrdiff_t)x * hstep];
		}
	}
}

static void
iris_pack_chroma_16(const uint16_t *plane_u, const uint16_t *plane_v, ptrdiff_t src_stride, int hstep, int vstep,
    uint16_t *dst, ptrdiff_t dst_stride, int cw, int ch, int right_shift)
{
	/* the rounding's addend: nothing of ten bits, two of twelve */
	const unsigned add = right_shift != 0 ? 1u << (right_shift - 1) : 0u;

	for (int y = 0; y < ch; y++, dst += dst_stride / 2) {
		const uint16_t *u = plane_u + (ptrdiff_t)y * vstep * src_stride, *v = plane_v + (ptrdiff_t)y * vstep * src_stride;
		int x = 0;
		if (plane_u == NULL || plane_v == NULL) {
			const uint16_t mid = (uint16_t)((512 + add) >> right_shift << 6);

			for (; x < cw; x++) {
				dst[2 * x] = dst[2 * x + 1] = mid;
			}
			continue;
		}
#if defined(__ARM_NEON)
		if (hstep == 1) {
			if (right_shift == 0) {
				for (; x + 8 <= cw; x += 8) {
					uint16x8x2_t uv;

					uv.val[0] = vshlq_n_u16(vld1q_u16(u + x), 6);
					uv.val[1] = vshlq_n_u16(vld1q_u16(v + x), 6);
					vst2q_u16(dst + 2 * x, uv);
				}
			} else {
				const uint16x8_t half = vdupq_n_u16(2);   /* of twelve bits: (v + 2) >> 2 rounds to ten */

				for (; x + 8 <= cw; x += 8) {
					uint16x8x2_t uv;

					uv.val[0] = vshlq_n_u16(vshrq_n_u16(vaddq_u16(vld1q_u16(u + x), half), 2), 6);
					uv.val[1] = vshlq_n_u16(vshrq_n_u16(vaddq_u16(vld1q_u16(v + x), half), 2), 6);
					vst2q_u16(dst + 2 * x, uv);
				}
			}
		}
#endif
		for (; x < cw; x++) {
			dst[2 * x] = (uint16_t)(((u[(ptrdiff_t)x * hstep] + add) >> right_shift) << 6);
			dst[2 * x + 1] = (uint16_t)(((v[(ptrdiff_t)x * hstep] + add) >> right_shift) << 6);
		}
	}
}

#endif /* VIDEOTOOLBOX_IRIS_PACK_H */
