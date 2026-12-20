/*
 * AV1 in software, by dav1d (2026-12-20, the Alldocube U880) -- included by videotoolbox_iris.c, after the pending table's functions
 * and before iris_close_hw_session().
 *
 * WHY. The tablet's video decoder cannot make an AV1 session: its firmware of 2024-07-24 dies at the second packet of one, whoever writes
 * the packets (the driver's, as Linux's iris has them: devices/u880/tools/chain/NOTES-AV1.md), and AV1 decode is not this SoC's to give
 * (its brief lists H.265 and VP9; the firmware is the tablet maker's to sign). So 'av01' is decoded here, in the process VideoToolbox
 * keeps the session in (videocodecd, where this library is given), by dav1d -- the decoder of VideoLAN, 1.5.5, built for iOS --, and
 * the pictures are put into the session's pixel buffers as the hardware's are.
 *
 * HOW. A decoder of AV1's is marked `software` when it is made (iris_sw_wanted), and then:
 *   - the session's start (iris_configure_session_Locked) reads the 'av1C' as before, sets the pixel buffer attributes as before (NV12
 *     of eight bits, P010 of ten: the two planes the pictures are packed into), opens no hardware session and opens dav1d instead;
 *   - each decode call gives its sample to dav1d as one temporal unit -- a MP4's sample as it is, its OBUs with their sizes; the
 *     'av1C''s OBUs (the sequence header, as a rule) put before the first sample's and before each sync sample's, as the hardware had
 *     them --, under the number (the tag) of the frame's entry in the pending table, which dav1d hands back with the picture it makes
 *     of it (Dav1dData.m.timestamp goes to Dav1dPicture.m.timestamp); the picture is taken in the call that has it ready -- with
 *     frame threads, two or three calls after its own --, packed into a pixel buffer of the session's and emitted for that frame;
 *   - the frames VideoToolbox asks for at the end (finish_delayed_frames): dav1d is drained of what its threads hold, each picture
 *     emitted for its frame, and the frames no picture came for are said dropped (not failed), as the hardware's are; the decoder is
 *     not reset there, as the hardware's session is not: a stream that goes on after the end keeps its reference pictures.
 * dav1d is asked for a picture once after each sample, as its own tools do: a second ask with no new data between has it give up the
 * pictures its frame threads hold, out of their order.
 */
#ifndef IRIS_VT_HOST_TEST
#ifndef VIDEOTOOLBOX_IRIS_SW_INC
#define VIDEOTOOLBOX_IRIS_SW_INC

#include <dav1d/dav1d.h>

#include "videotoolbox_iris_pack.h"

#define IRIS_SW_THREADS           4                        /* dav1d's threads (a file /hakios/etc/iris-vt-av1-threads: 1 to 16) */
#define IRIS_SW_PEND_MOST         24u                      /* of IRIS_VT_PENDING_MAX: the frames waiting for a picture before the oldest is given up */
#define IRIS_SW_SIZE_MOST         (64u * 1024u * 1024u)    /* pixels: the picture's limit given to dav1d (8K is 33 millions) */
#define IRIS_SW_FOURCC(f)         (int)(((f) >> 24) & 0xff), (int)(((f) >> 16) & 0xff), (int)(((f) >> 8) & 0xff), (int)((f) & 0xff)

/* a small whole number in a file of the image (/hakios/etc/NAME): `otherwise` when the file is not there or says nothing that fits */
static int
iris_sw_file_int(const char *path, int low, int high, int otherwise)
{
	int fd = iris_sys_open(path, O_RDONLY | O_CLOEXEC), value = 0, digits = 0;
	char text[16];
	ssize_t n;

	if (fd < 0) {
		return otherwise;
	}
	n = read(fd, text, sizeof(text) - 1u);
	(void)iris_sys_close(fd);
	if (n <= 0) {
		return otherwise;
	}
	for (ssize_t i = 0; i < n; i++) {
		if (text[i] < '0' || text[i] > '9') {
			break;
		}
		value = value * 10 + (text[i] - '0');
		digits++;
		if (value > 1000000) {
			break;
		}
	}
	return digits != 0 && value >= low && value <= high ? value : otherwise;
}

/* AV1 is the software's unless a file /hakios/etc/iris-vt-av1-hw asks for the hardware's -- which, by the kernel's gate, makes no
 * AV1 session on this tablet unless the kernel is told iris_av1=1 (drivers/board/iris_ioctl.h) */
static bool
iris_sw_wanted(uint32_t iris_codec)
{
	int fd;

	if (iris_codec != IRIS_CODEC_AV1) {
		return false;
	}
	fd = iris_sys_open("/hakios/etc/iris-vt-av1-hw", O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return true;
	}
	(void)iris_sys_close(fd);
	return false;
}

static void
iris_sw_log(void *cookie, const char *format, va_list ap)
{
	struct iris_vt_decoder *dec = (struct iris_vt_decoder *)cookie;
	char line[300];

	if (dec->sw_errors_said++ < 16u) {
		vsnprintf(line, sizeof(line), format, ap);
		iris_plugin_log("iris_vt[%d]: dav1d says: %s", getpid(), line);
	}
}

/* (a diagnostic) what the session was: its samples, its pictures, what the decode calls took (the time the caller waited: the packing, and
 * dav1d's when its frame threads were all busy), and the rate the pictures came at. Said when VideoToolbox asks for the delayed frames (a
 * film's end: a player keeps its decoder after that, and the session's end may never come while the system runs) and at the end itself,
 * each once for the pictures that came since it was said last. */
static void
iris_sw_say_cost(struct iris_vt_decoder *dec)
{
	const uint64_t between = dec->sw_last_picture_ns - dec->sw_first_picture_ns;

	if (dec->next_tag == 0 || dec->sw_pictures == dec->sw_cost_pictures) {
		return;
	}
	dec->sw_cost_pictures = dec->sw_pictures;
	iris_plugin_log("iris_vt[%d]: the software session so far: %llu samples, %llu pictures, %llu ms in the decode calls in all, the longest "
	    "%llu ms", getpid(), (unsigned long long)dec->next_tag, (unsigned long long)dec->sw_pictures,
	    (unsigned long long)(dec->sw_decode_ns / 1000000ull), (unsigned long long)(dec->sw_decode_most / 1000000ull));
	if (dec->sw_pictures > 1u && between != 0) {
		iris_plugin_log(", %.1f ms a picture from the first to the last (%.1f a second)", (double)between / 1e6 / (double)(dec->sw_pictures - 1u),
		    (double)(dec->sw_pictures - 1u) * 1e9 / (double)between);
	}
	iris_plugin_log(", %u x %u of %u bits, %d threads\n", dec->width, dec->height, (unsigned)dec->bit_depth, dec->sw_threads);
}

static void
iris_sw_close(struct iris_vt_decoder *dec)
{
	iris_sw_say_cost(dec);
	if (dec->dav1d != NULL) {
		dav1d_close(&dec->dav1d);       /* its threads are joined there; the pictures out are copies, in the pixel buffers */
		dec->dav1d = NULL;
	}
	dec->sent_params = false;
}

static OSStatus
iris_sw_open_Locked(struct iris_vt_decoder *dec)
{
	Dav1dSettings settings;
	int res;

	iris_sw_close(dec);
	memset(&settings, 0, sizeof(settings));
	dav1d_default_settings(&settings);
	settings.n_threads = dec->sw_threads;
	settings.frame_size_limit = IRIS_SW_SIZE_MOST;
	settings.logger.cookie = dec;
	settings.logger.callback = iris_sw_log;
	res = dav1d_open(&dec->dav1d, &settings);
	if (res < 0 || dec->dav1d == NULL) {
		iris_plugin_log("iris_vt[%d]: dav1d %s is not opened (%d threads): %d\n", getpid(), dav1d_version(), settings.n_threads, res);
		dec->dav1d = NULL;
		return kVTVideoDecoderMalfunctionErr;
	}
	iris_plugin_log("iris_vt[%d]: AV1 is decoded in software: dav1d %s is opened, %d thread%s\n", getpid(), dav1d_version(),
	    settings.n_threads, settings.n_threads == 1 ? "" : "s");
	return noErr;
}

static uint32_t
iris_pending_count(const struct iris_vt_decoder *dec)
{
	uint32_t n = 0;

	for (uint32_t i = 0; i < IRIS_VT_PENDING_MAX; i++) {
		n += dec->pending[i].in_use != 0;
	}
	return n;
}

/* The oldest frame waiting for a picture: its entry's tag (0: none). */
static uint64_t
iris_pending_oldest(const struct iris_vt_decoder *dec)
{
	uint64_t tag = 0;

	for (uint32_t i = 0; i < IRIS_VT_PENDING_MAX; i++) {
		if (dec->pending[i].in_use && (tag == 0 || dec->pending[i].tag < tag)) {
			tag = dec->pending[i].tag;
		}
	}
	return tag;
}

/* One picture of dav1d's into the pixel buffer: the luma as it is, the chroma interleaved (videotoolbox_iris_pack.h). The buffer is
 * of the format the session's attributes asked for, and at least the picture's size -- else it is not filled. */
static OSStatus
iris_sw_fill(struct iris_vt_decoder *dec, const Dav1dPicture *p, CVPixelBufferRef pb)
{
	const int w = p->p.w, h = p->p.h, cw = (w + 1) >> 1, ch = (h + 1) >> 1;
	const bool two = p->p.bpc > 8;
	const int right_shift = p->p.bpc >= 12 ? 2 : 0;
	const OSType want = two ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
	const int layout = (int)p->p.layout;
	const int hstep = layout == DAV1D_PIXEL_LAYOUT_I444 || layout == DAV1D_PIXEL_LAYOUT_I422 ? 2 : 1;
	const int vstep = layout == DAV1D_PIXEL_LAYOUT_I444 ? 2 : 1;
	const bool has_uv = layout != DAV1D_PIXEL_LAYOUT_I400 && p->data[1] != NULL && p->data[2] != NULL;
	OSStatus status = noErr;
	CVReturn locked;
	uint8_t *y, *uv;
	ptrdiff_t ys, uvs;

	{
		/* (a diagnostic, as the hardware's: the first two pixel buffers of VideoToolbox's: what they are) */
		static uint32_t buffers_said;

		if (buffers_said++ < 2u) {
			OSType got = CVPixelBufferGetPixelFormatType(pb);

			iris_plugin_log("iris_vt[%d]: a pixel buffer of VideoToolbox's: '%c%c%c%c', %zd x %zd, %zd planes, %zd and %zd bytes a row; the picture "
			    "%d x %d of %d bits, layout %d, strides %d and %d\n", getpid(), IRIS_SW_FOURCC(got), CVPixelBufferGetWidth(pb),
			    CVPixelBufferGetHeight(pb), CVPixelBufferGetPlaneCount(pb), CVPixelBufferGetBytesPerRowOfPlane(pb, 0),
			    CVPixelBufferGetBytesPerRowOfPlane(pb, 1), w, h, (int)p->p.bpc, layout, (int)p->stride[0], (int)p->stride[1]);
		}
	}
	if (CVPixelBufferGetPixelFormatType(pb) != want || CVPixelBufferGetPlaneCount(pb) != 2 ||
	    CVPixelBufferGetWidthOfPlane(pb, 0) < (size_t)w || CVPixelBufferGetHeightOfPlane(pb, 0) < (size_t)h ||
	    CVPixelBufferGetWidthOfPlane(pb, 1) < (size_t)cw || CVPixelBufferGetHeightOfPlane(pb, 1) < (size_t)ch) {
		if (dec->sw_errors_said++ < 8u) {
			OSType got = CVPixelBufferGetPixelFormatType(pb);

			iris_plugin_log("iris_vt[%d]: the pixel buffer is '%c%c%c%c' %zd x %zd, %zd planes: not the picture's '%c%c%c%c' %d x %d\n", getpid(),
			    (int)((got >> 24) & 0xff), (int)((got >> 16) & 0xff), (int)((got >> 8) & 0xff), (int)(got & 0xff),
			    CVPixelBufferGetWidth(pb), CVPixelBufferGetHeight(pb), CVPixelBufferGetPlaneCount(pb),
			    (int)((want >> 24) & 0xff), (int)((want >> 16) & 0xff), (int)((want >> 8) & 0xff), (int)(want & 0xff), w, h);
		}
		return kVTVideoDecoderMalfunctionErr;
	}
	locked = CVPixelBufferLockBaseAddress(pb, 0);
	if (locked != kCVReturnSuccess) {
		if (dec->sw_errors_said++ < 8u) {
			iris_plugin_log("iris_vt[%d]: a picture's pixel buffer is not locked: %d\n", getpid(), (int)locked);
		}
		return kVTVideoDecoderMalfunctionErr;
	}
	y = (uint8_t *)CVPixelBufferGetBaseAddressOfPlane(pb, 0);
	uv = (uint8_t *)CVPixelBufferGetBaseAddressOfPlane(pb, 1);
	ys = (ptrdiff_t)CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
	uvs = (ptrdiff_t)CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
	if (y == NULL || uv == NULL) {
		status = kVTVideoDecoderMalfunctionErr;
	} else if (!two) {
		iris_pack_luma_8((const uint8_t *)p->data[0], p->stride[0], y, ys, w, h);
		iris_pack_chroma_8(has_uv ? (const uint8_t *)p->data[1] : NULL, has_uv ? (const uint8_t *)p->data[2] : NULL, p->stride[1], hstep,
		    vstep, uv, uvs, cw, ch);
	} else {
		iris_pack_luma_16((const uint16_t *)p->data[0], p->stride[0] / 2, (uint16_t *)y, ys, w, h, right_shift);
		iris_pack_chroma_16(has_uv ? (const uint16_t *)p->data[1] : NULL, has_uv ? (const uint16_t *)p->data[2] : NULL, p->stride[1] / 2,
		    hstep, vstep, (uint16_t *)uv, uvs, cw, ch, right_shift);
	}
	CVPixelBufferUnlockBaseAddress(pb, 0);
	return status;
}

/* The frame that asked for this picture is answered with it (the picture is given up here, whatever comes of it). */
static void
iris_sw_emit_Locked(struct iris_vt_decoder *dec, Dav1dPicture *p)
{
	VTDecodeFrameRef ref = iris_pending_pop(dec, (uint64_t)p->m.timestamp);
	CVPixelBufferRef pb = NULL;
	OSStatus status = noErr;

	if (ref == NULL) {
		/* a picture nobody waits for: its frame was given up, or it is shown again by a "show existing frame" */
		if (dec->sw_errors_said++ < 8u) {
			iris_plugin_log("iris_vt[%d]: a picture of %d x %d whose frame waits no more (the tag %lld): not shown\n", getpid(), p->p.w,
			    p->p.h, (long long)p->m.timestamp);
		}
		dav1d_picture_unref(p);
		return;
	}
	if (dec->own_pool == NULL) {
		status = VTDecoderSessionCreatePixelBuffer(dec->session, ref, &pb);
	} else {
		status = CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, dec->own_pool, &pb);
	}
	if (status == noErr && pb == NULL) {
		status = kVTVideoDecoderMalfunctionErr;
	}
	if (status == noErr) {
		status = iris_sw_fill(dec, p, pb);
	}
	if (status == noErr) {
		status = VTDecoderSessionEmitDecodedFrame(dec->session, ref, noErr, 0, pb);
		if (status != noErr && dec->sw_errors_said++ < 8u) {
			iris_plugin_log("iris_vt[%d]: VideoToolbox does not take a picture of dav1d's (the frame %p): %d\n", getpid(), ref, (int)status);
		}
	} else {
		(void)VTDecoderSessionEmitDecodedFrame(dec->session, ref, status, kVTDecodeInfo_FrameDropped, NULL);
		if (dec->sw_errors_said++ < 8u) {
			iris_plugin_log("iris_vt[%d]: a picture of dav1d's is not made a pixel buffer (the frame %p): %d\n", getpid(), ref, (int)status);
		}
	}
	if (pb != NULL) {
		CFRelease(pb);
	}
	dav1d_picture_unref(p);
	if (dec->sw_pictures == 0u) {
		dec->sw_first_picture_ns = iris_now_ns();
	}
	dec->sw_last_picture_ns = iris_now_ns();
	dec->sw_pictures++;
}

/* A frame whose data dav1d could not decode: answered as the hardware's damaged pictures are. `res` is what dav1d said. */
static void
iris_sw_error_Locked(struct iris_vt_decoder *dec, int res)
{
	Dav1dDataProps props;
	VTDecodeFrameRef ref;

	memset(&props, 0, sizeof(props));
	if (dav1d_get_decode_error_data_props(dec->dav1d, &props) != 0) {
		return;
	}
	ref = iris_pending_pop(dec, (uint64_t)props.timestamp);
	if (dec->sw_errors_said++ < 16u) {
		iris_plugin_log("iris_vt[%d]: dav1d could not decode a temporal unit (%d: %s): the tag %lld, its frame %s\n", getpid(), res,
		    strerror(DAV1D_ERR(res)), (long long)props.timestamp, ref != NULL ? "is said damaged" : "waits no more");
	}
	if (ref != NULL) {
		(void)VTDecoderSessionEmitDecodedFrame(dec->session, ref, kVTVideoDecoderBadDataErr, kVTDecodeInfo_FrameDropped, NULL);
	}
}

/* One ask of dav1d for a picture: once after each sample, as its own tools do. */
static void
iris_sw_take_Locked(struct iris_vt_decoder *dec)
{
	Dav1dPicture p;
	int res;

	memset(&p, 0, sizeof(p));
	res = dav1d_get_picture(dec->dav1d, &p);
	if (res == 0) {
		iris_sw_emit_Locked(dec, &p);
	} else if (res != DAV1D_ERR(EAGAIN)) {
		iris_sw_error_Locked(dec, res);
	}
}

/* The sample, with the prefix before it where one is put, given to dav1d under the tag; what is ready is taken out. */
static OSStatus
iris_sw_feed_Locked(struct iris_vt_decoder *dec, const uint8_t *sample, size_t sample_len, const uint8_t *prefix, size_t prefix_len,
    uint64_t tag)
{
	Dav1dData data;
	uint8_t *bytes;
	OSStatus status = noErr;

	memset(&data, 0, sizeof(data));
	bytes = dav1d_data_create(&data, prefix_len + sample_len);
	if (bytes == NULL) {
		return memFullErr;
	}
	if (prefix_len != 0) {
		memcpy(bytes, prefix, prefix_len);
	}
	memcpy(bytes + prefix_len, sample, sample_len);
	data.m.timestamp = (int64_t)tag;
	data.m.size = data.sz;
	for (;;) {
		int res = dav1d_send_data(dec->dav1d, &data);

		if (res == 0) {
			break;
		}
		if (res == DAV1D_ERR(EAGAIN)) {
			/* the decoder holds the sample before still: a picture taken out lets it go on */
			iris_sw_take_Locked(dec);
			if (data.data == NULL) {
				break;
			}
			continue;
		}
		if (dec->sw_errors_said++ < 16u) {
			iris_plugin_log("iris_vt[%d]: dav1d does not take a temporal unit of %zu bytes (%d: %s)\n", getpid(), prefix_len + sample_len,
			    res, strerror(DAV1D_ERR(res)));
		}
		dav1d_data_unref(&data);
		status = kVTVideoDecoderBadDataErr;
		break;
	}
	dec->sent_params = true;
	iris_sw_take_Locked(dec);
	return status;
}

/* A decode call: as the hardware's path begins (the sample's bytes, contiguous or a copy), then dav1d's. The caller holds the lock
 * and the session; a frame that fails is answered by the caller as the hardware's are. */
static OSStatus
iris_sw_decode_Locked(struct iris_vt_decoder *dec, VTDecodeFrameRef frame_ref, CMSampleBufferRef sample_buf)
{
	CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample_buf);
	size_t sample_len = block != NULL ? CMBlockBufferGetDataLength(block) : 0;
	size_t len_at_off = 0, total_len = 0;
	char *contig_ptr = NULL;
	const uint8_t *raw_src = NULL;
	uint8_t *heap_copy = NULL;
	uint64_t tag;
	OSStatus status;

	if (sample_len == 0 || sample_len > IRIS_VT_BITSTREAM_CAP) {
		return kVTVideoDecoderBadDataErr;
	}
	if (dec->dav1d == NULL) {
		status = iris_sw_open_Locked(dec);
		if (status != noErr) {
			return status;
		}
	}
	if (CMBlockBufferGetDataPointer(block, 0, &len_at_off, &total_len, &contig_ptr) == kCMBlockBufferNoErr &&
	    contig_ptr != NULL && len_at_off == sample_len) {
		raw_src = (const uint8_t *)contig_ptr;
	} else {
		heap_copy = (uint8_t *)malloc(sample_len);
		if (heap_copy == NULL) {
			return memFullErr;
		}
		if (CMBlockBufferCopyDataBytes(block, 0, sample_len, heap_copy) != kCMBlockBufferNoErr) {
			free(heap_copy);
			return kVTVideoDecoderBadDataErr;
		}
		raw_src = heap_copy;
	}

	/* the frames waiting for a picture: at most IRIS_SW_PEND_MOST; past it the oldest is given up, said dropped and not failed
	 * (a stream dav1d makes no pictures of, after an error: VideoToolbox's calls would otherwise wait for it at the end) */
	while (iris_pending_count(dec) >= IRIS_SW_PEND_MOST) {
		uint64_t oldest = iris_pending_oldest(dec);

		if (oldest == 0) {
			break;
		}
		{
			VTDecodeFrameRef given_up = iris_pending_pop(dec, oldest);

			if (dec->sw_errors_said++ < 16u) {
				iris_plugin_log("iris_vt[%d]: %u frames wait for a picture: the oldest (the tag %llu) is dropped\n", getpid(),
				    (unsigned)IRIS_SW_PEND_MOST, (unsigned long long)oldest);
			}
			(void)VTDecoderSessionEmitDecodedFrame(dec->session, given_up, noErr, kVTDecodeInfo_FrameDropped, NULL);
		}
	}

	tag = ++dec->next_tag;
	if (!iris_pending_push(dec, tag, frame_ref)) {
		free(heap_copy);
		return kVTVideoDecoderMalfunctionErr;
	}
	{
		/* the entry is in the table before the sample is given: a picture may come out of the giving itself (a keyframe's) */
		const bool prepend = !dec->sent_params || iris_sample_is_sync(sample_buf);
		const OSType format = dec->bit_depth == 10u ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange :
			kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;

		if (tag == 1) {
			iris_plugin_log("iris_vt[%d]: the first sample of AV1 to dav1d: %zu bytes%s (%u x %u, %u bits, the pixel buffers '%c%c%c%c')\n",
			    getpid(), sample_len, prepend ? ", the record's OBUs before it" : "", dec->width, dec->height, (unsigned)dec->bit_depth,
			    IRIS_SW_FOURCC(format));
		}
		status = iris_sw_feed_Locked(dec, raw_src, sample_len, prepend ? dec->param_annexb : NULL, prepend ? dec->param_annexb_len : 0, tag);
	}
	if (status != noErr) {
		(void)iris_pending_pop(dec, tag);
	}
	free(heap_copy);
	return status;
}

/* The frames VideoToolbox asks for at the end: dav1d drained of what its threads hold (a second ask with no new data between has it
 * give up what its frame threads hold), each picture for its frame; the frames no picture came for said dropped. The next sample
 * brings the sequence header again (it is put before it), and dav1d keeps the reference pictures, as the hardware keeps them. */
static OSStatus
iris_sw_finish_Locked(struct iris_vt_decoder *dec)
{
	Dav1dPicture p;
	unsigned taken = 0;

	if (dec->dav1d == NULL) {
		return noErr;
	}
	for (;;) {
		int res;

		memset(&p, 0, sizeof(p));
		res = dav1d_get_picture(dec->dav1d, &p);
		if (res == 0) {
			iris_sw_emit_Locked(dec, &p);
		} else if (res != DAV1D_ERR(EAGAIN)) {
			iris_sw_error_Locked(dec, res);
		} else {
			break;
		}
		if (++taken > 8u * IRIS_VT_PENDING_MAX) {
			break;
		}
	}
	iris_pending_abort_all(dec, noErr);
	dec->sent_params = false;
	iris_sw_say_cost(dec);
	return noErr;
}

#endif /* VIDEOTOOLBOX_IRIS_SW_INC */
#endif /* !IRIS_VT_HOST_TEST */
