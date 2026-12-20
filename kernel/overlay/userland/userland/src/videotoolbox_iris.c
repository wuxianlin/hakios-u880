/*
 * iOS 26 VideoToolbox hardware decoder plugin for Qualcomm's Iris video decoder (/dev/hakios-iris; on the Alldocube
 * U880 a VPU 3.3, drivers/board/iris*.c -- the reference port's plug-in, where it was seen decoding on a VPU 3.5).
 * Probes IRIS_IOC_GET_INFO at load time and registers 'avc1', 'hvc1', and 'hev1' only when
 * IRIS_INFO_HW_READY is set; otherwise leaves Apple's software decoders untouched.
 *
 * VP9 ('vp09') and AV1 ('av01') since 2026-12-17: what the firmware says it decodes (IRIS_CODEC_MASK_VP9, _AV1). Their
 * samples are given to it as they are -- for VP9 the frame, for AV1 the temporal unit, its OBUs with their sizes, as an
 * MP4's samples and a WebM's have them --, AV1's with the sequence header of its 'av1C' before the first sample and before
 * each sync sample's, as H.264's parameter sets are (the firmware reads the headers itself: no stateless controls, as
 * Linux's iris has none).
 *
 * AV1 ('av01') in software since 2026-12-20, on the Alldocube U880: the tablet's firmware makes no AV1 session (NOTES-AV1.md), so the
 * codec is decoded by dav1d in the process VideoToolbox keeps the session in (videotoolbox_iris_sw.inc, linked in by the
 * plug-in's build with dav1d 1.5.5's library, built for iOS), the pictures into the session's pixel buffers as the hardware's are; 'av01' is
 * registered whether or not the decoder is up, unless /hakios/etc/iris-vt-av1-hw asks for the hardware's -- all of it where IRIS_VT_DAV1D
 * is defined; without it the plug-in is as it was: 'av01' the hardware's alone.
 */
#include <errno.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifndef _SYS_HAKIOS_IRIS_H_
#define _SYS_HAKIOS_IRIS_H_
#define IRIS_ABI_VERSION        1u
#define IRIS_CODEC_H264         1u
#define IRIS_CODEC_HEVC         2u
#define IRIS_CODEC_VP9          5u
#define IRIS_CODEC_AV1          7u
#define IRIS_CODEC_MASK_H264    (1u << IRIS_CODEC_H264)
#define IRIS_CODEC_MASK_HEVC    (1u << IRIS_CODEC_HEVC)
#define IRIS_CODEC_MASK_VP9     (1u << IRIS_CODEC_VP9)
#define IRIS_CODEC_MASK_AV1     (1u << IRIS_CODEC_AV1)
#define IRIS_INFO_DEV_PRESENT   0x01u
#define IRIS_INFO_FW_PRESENT    0x02u
#define IRIS_INFO_HW_READY      0x04u
#define IRIS_FRAME_DECODED      0x01u
#define IRIS_FRAME_CORRUPT      0x02u
#define IRIS_FRAME_NEED_MORE    0x04u
#define IRIS_FRAME_DRAIN        0x08u
#define IRIS_FRAME_POLL         0x10u

struct iris_device_info {
	uint32_t version;
	uint32_t flags;
	uint32_t codecs_mask;
	uint32_t max_width;
	uint32_t max_height;
	uint32_t fw_size;
};

struct iris_session_params {
	uint32_t codec_type;
	uint32_t width;
	uint32_t height;
	uint32_t session_id;
};

struct iris_decode_frame {
	uint32_t session_id;
	uint32_t input_len;
	uint64_t input_user_addr;
	uint64_t in_tag;
	uint64_t out_tag;
	uint64_t out_user_y;
	uint64_t out_user_uv;
	uint32_t out_stride;
	uint32_t flags;
};

#define IRIS_IOC_OPEN_SESSION   _IOWR('V', 1, struct iris_session_params)
#define IRIS_IOC_DECODE_FRAME   _IOWR('V', 2, struct iris_decode_frame)
#define IRIS_IOC_CLOSE_SESSION  _IOW('V', 3, uint32_t)
#define IRIS_IOC_GET_INFO       _IOR('V', 4, struct iris_device_info)
#define IRIS_IOC_FLUSH_SESSION  _IOW('V', 5, uint32_t)
#define IRIS_IOC_CYCLE         _IOW('V', 6, uint32_t)

/* How many surfaces of a height (the pictures of a session) are held by others: by another program or by the kernel (a
 * swap, a GPU buffer) -- patch-iris-u880-27.py */
struct iris_held {
	uint32_t height;
	uint32_t count;
};

#define IRIS_IOC_HELD          _IOWR('V', 7, struct iris_held)
#endif /* _SYS_HAKIOS_IRIS_H_ */

#ifndef IRIS_VT_HOST_TEST
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>
#ifdef IRIS_VT_DAV1D
#include <dav1d/dav1d.h>                  /* (AV1 by software: IRIS_VT_DAV1D is defined where dav1d is linked in: the plug-in's build) */
#endif

/* VT passes a borrowed context handle and a pointer-sized integer frame token.
 * Neither has a CF object header; return each frame token unchanged to VT.
 */
typedef struct OpaqueVTDecoderSession *VTDecoderSessionRef;
typedef void *VTDecodeFrameRef;

extern const CFStringRef kVTVideoDecoder_IsHardwareAccelerated;
extern const CFStringRef kVTVideoDecoderInfo_Rating;

extern CFTypeID VTVideoDecoderGetClassID(void);
extern OSStatus CMDerivedObjectCreate(CFAllocatorRef allocator, const void *vtable, CFTypeID classID, CFTypeRef *outObject);
extern void *CMBaseObjectGetDerivedStorage(CFTypeRef obj);
extern OSStatus VTRegisterVideoDecoderWithInfo(CMVideoCodecType codecType, CFDictionaryRef decoderInfo,
    OSStatus (*createInstance)(CMVideoCodecType codecType, CFAllocatorRef allocator, CFTypeRef *outDecoder));
extern OSStatus VTDecoderSessionSetPixelBufferAttributes(VTDecoderSessionRef session, CFDictionaryRef attributes);
extern CFDictionaryRef VTDecoderSessionGetDestinationPixelBufferAttributes(VTDecoderSessionRef session);
/* (VideoToolbox has this word; the SDK's stub for it has not: dlsym finds it when it is first asked for) */
typedef OSStatus (*iris_copy_resolved_t)(VTDecoderSessionRef session, CFAllocatorRef allocator, CFDictionaryRef *out);
extern OSStatus VTDecoderSessionCreatePixelBuffer(VTDecoderSessionRef session, VTDecodeFrameRef frameRef, CVPixelBufferRef *outPixelBuffer);
extern OSStatus VTDecoderSessionEmitDecodedFrame(VTDecoderSessionRef session, VTDecodeFrameRef frameRef,
    OSStatus status, VTDecodeInfoFlags infoFlags, CVImageBufferRef imageBuffer);

static int
iris_sys_open(const char *path, int flags)
{
	return open(path, flags);
}

static int
iris_sys_close(int fd)
{
	return close(fd);
}

static int
iris_sys_ioctl(int fd, unsigned long cmd, void *arg)
{
	return ioctl(fd, cmd, arg);
}
#endif /* !IRIS_VT_HOST_TEST */

#if defined(__has_feature) && __has_feature(ptrauth_calls)
#include <ptrauth.h>
#define IRIS_PAC_DA(disc) __ptrauth(ptrauth_key_asda, 1, disc)
#define IRIS_PAC_IA(disc) __ptrauth(ptrauth_key_asia, 1, disc)
#else
#define IRIS_PAC_DA(disc)
#define IRIS_PAC_IA(disc)
#endif

#ifndef paramErr
#define paramErr                        ((OSStatus)-50)
#endif
#ifndef memFullErr
#define memFullErr                      ((OSStatus)-108)
#endif
#define IRIS_CM_PROP_NOT_FOUND          ((OSStatus)-12784)
#define IRIS_CM_PROP_NOT_SUPPORTED      ((OSStatus)-12787)
#define IRIS_VT_PENDING_MAX             32u
#define IRIS_VT_PARAM_CAP               16384u
#define IRIS_VT_BITSTREAM_CAP           (4u * 1024u * 1024u)
/* the driver keeps 512 bytes of the input's 4 MiB to itself (iris_hfi_decode_frame: IRIS_MAX_BITSTREAM_BYTES - 512) */
#define IRIS_VT_HFI_INPUT_LIMIT         (IRIS_VT_BITSTREAM_CAP - 512u)

struct iris_cm_base_class {
	size_t version;
	size_t derived_storage_size;
	OSStatus (* IRIS_PAC_IA(0x201c) initialize)(CFTypeRef obj);
	OSStatus (* IRIS_PAC_IA(0x3af8) invalidate)(CFTypeRef obj);
	void (* IRIS_PAC_IA(0x5680) finalize)(CFTypeRef obj);
	CFStringRef (* IRIS_PAC_IA(0xf18e) copy_debug_description)(CFTypeRef obj);
	OSStatus (* IRIS_PAC_IA(0x9725) copy_property)(CFTypeRef obj, CFStringRef key, CFAllocatorRef allocator, void *out_val);
	OSStatus (* IRIS_PAC_IA(0x2724) set_property)(CFTypeRef obj, CFStringRef key, CFTypeRef val);
	Boolean (* IRIS_PAC_IA(0xd563) equal)(CFTypeRef a, CFTypeRef b);
	CFHashCode (* IRIS_PAC_IA(0x06e4) hash)(CFTypeRef obj);
};

struct iris_vt_decoder_class {
	size_t version;
	OSStatus (* IRIS_PAC_IA(0x7be9) start_session)(CFTypeRef decoder, VTDecoderSessionRef session, CMVideoFormatDescriptionRef format_desc);
	OSStatus (* IRIS_PAC_IA(0xaf83) decode_frame)(CFTypeRef decoder, VTDecodeFrameRef frame_ref, CMSampleBufferRef sample_buf,
	    VTDecodeFrameFlags decode_flags, VTDecodeInfoFlags *info_flags_out);
	OSStatus (* IRIS_PAC_IA(0x50eb) copy_supported_properties)(CFTypeRef decoder, CFDictionaryRef *out_props);
	void (* IRIS_PAC_IA(0x2568) slot_20)(void);
	void (* IRIS_PAC_IA(0xb0f8) slot_28)(void);
	Boolean (* IRIS_PAC_IA(0x3f3c) can_accept_format)(CFTypeRef decoder, CMFormatDescriptionRef new_format);
	OSStatus (* IRIS_PAC_IA(0xbfc3) finish_delayed_frames)(CFTypeRef decoder);
	OSStatus (* IRIS_PAC_IA(0x9605) reset_format)(CFTypeRef decoder, VTDecoderSessionRef session, CMVideoFormatDescriptionRef format_desc);
	void (* IRIS_PAC_IA(0xba86) slot_48)(void);
};

struct iris_cm_vtable {
	uintptr_t reserved;
	const struct iris_cm_base_class * IRIS_PAC_DA(0xb911) base_class;
	const struct iris_vt_decoder_class * IRIS_PAC_DA(0x2356) derived_class;
};

struct iris_pending_frame {
	bool in_use;
	uint64_t tag;
	VTDecodeFrameRef frame_ref;
};

struct iris_vt_decoder {
	pthread_mutex_t lock;
	bool lock_init;
	CMVideoCodecType codec;
	uint32_t iris_codec;
	int fd;
	uint32_t session_id;
	uint32_t width;
	uint32_t height;
	uint8_t bit_depth;                  /* 8, or 10 for HEVC Main 10: the pictures are 'x420' (two bytes a sample) */
	uint8_t nal_len_size;
	bool sent_params;
	bool ioctl_error_reported;
	VTDecoderSessionRef session;
	uint8_t *param_annexb;
	size_t param_annexb_len;
	uint8_t *annexb_buf;
	size_t annexb_cap;
	uint64_t next_tag;
	struct iris_pending_frame pending[IRIS_VT_PENDING_MAX];
	uint32_t errors_said;                  /* the words of an error: the first few only */
	CVPixelBufferPoolRef own_pool;         /* (an experiment, 2026-12-10: patch-vt-plugin-10.py) a bounded pool of the
	                                    * plug-in's (a file /hakios/etc/iris-vt-own-pool), or NULL */
	uint32_t held_said;                   /* (patch-vt-plugin-11.py) how many pictures held back too long were said */
	bool software;                       /* (2026-12-20) AV1 by dav1d in this process (iris_sw_wanted): no hardware session */
#ifdef IRIS_VT_DAV1D
	Dav1dContext *dav1d;                  /* the software decoder's, while the session lasts */
	int sw_threads;                       /* its threads */
#endif
	uint32_t sw_errors_said;
	uint64_t sw_pictures;                 /* the pictures of dav1d's emitted */
	uint64_t sw_decode_ns;                /* the time spent in the decode calls, in all */
	uint64_t sw_decode_most;              /* the longest of them */
	uint64_t sw_first_picture_ns;         /* when the first picture was emitted, and the last */
	uint64_t sw_last_picture_ns;
	uint64_t sw_cost_pictures;           /* the pictures when the session's cost was said last */
};

static void
iris_plugin_log(const char *format, ...)
{
	char line[256];
	va_list ap;

	va_start(ap, format);
	int n = vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	if (n > 0) {
		size_t len = (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1u;
		(void)write(STDERR_FILENO, line, len);
	}
}

#include <mach/mach_time.h>

/* (a diagnostic, 2026-12-10: patch-vt-plugin-6.py) the clock of the lines below: mach_absolute_time's nanoseconds */
static uint64_t
iris_now_ns(void)
{
	static mach_timebase_info_data_t base;
	if (base.denom == 0) (void)mach_timebase_info(&base);
	return mach_absolute_time() * base.numer / base.denom;
}

/* (a diagnostic, 2026-12-10: patch-vt-plugin-8.py) a CoreFoundation object's description, whole: the lines of the plug-in
 * hold 256 letters; this holds as many as the description has */
static void
iris_plugin_say_cf(CFTypeRef what)
{
	if (what == NULL) {
		(void)write(STDERR_FILENO, "(none)\n", 7);
		return;
	}
	CFStringRef text = CFCopyDescription(what);

	if (text == NULL) {
		return;
	}
	CFIndex bytes = CFStringGetMaximumSizeForEncoding(CFStringGetLength(text), kCFStringEncodingUTF8) + 1;
	char *utf8 = (char *)malloc((size_t)bytes);

	if (utf8 != NULL && CFStringGetCString(text, utf8, bytes, kCFStringEncodingUTF8)) {
		(void)write(STDERR_FILENO, utf8, strlen(utf8));
		(void)write(STDERR_FILENO, "\n", 1);
	}
	free(utf8);
	CFRelease(text);
}

static bool
iris_append_annexb_nal(uint8_t *dst, size_t cap, size_t *io_len, const uint8_t *nal, size_t nal_len)
{
	if (nal_len == 0 || *io_len + 4u + nal_len > cap) {
		return false;
	}
	size_t off = *io_len;
	if (dst != NULL) {
		dst[off + 0] = 0x00;
		dst[off + 1] = 0x00;
		dst[off + 2] = 0x00;
		dst[off + 3] = 0x01;
		memcpy(dst + off + 4u, nal, nal_len);
	}
	*io_len = off + 4u + nal_len;
	return true;
}

static bool
iris_parse_avcc(const uint8_t *data, size_t len, uint8_t *out_nal_len_size,
    uint8_t *out_annexb, size_t cap, size_t *out_annexb_len)
{
	if (data == NULL || len < 7u) {
		return false;
	}
	*out_nal_len_size = (uint8_t)((data[4] & 0x03u) + 1u);
	if (*out_nal_len_size == 3u) {
		return false;
	}
	size_t off = 5u;
	size_t out_len = 0;
	uint8_t num_sps = data[off++] & 0x1fu;
	for (uint8_t i = 0; i < num_sps; i++) {
		if (off + 2u > len) {
			return false;
		}
		uint16_t nlen = (uint16_t)(((uint16_t)data[off] << 8) | data[off + 1u]);
		off += 2u;
		if (off + nlen > len || !iris_append_annexb_nal(out_annexb, cap, &out_len, data + off, nlen)) {
			return false;
		}
		off += nlen;
	}
	if (off + 1u > len) {
		return false;
	}
	uint8_t num_pps = data[off++];
	for (uint8_t i = 0; i < num_pps; i++) {
		if (off + 2u > len) {
			return false;
		}
		uint16_t nlen = (uint16_t)(((uint16_t)data[off] << 8) | data[off + 1u]);
		off += 2u;
		if (off + nlen > len || !iris_append_annexb_nal(out_annexb, cap, &out_len, data + off, nlen)) {
			return false;
		}
		off += nlen;
	}
	*out_annexb_len = out_len;
	return true;
}

static bool
iris_parse_hvcc(const uint8_t *data, size_t len, uint8_t *out_nal_len_size,
    uint8_t *out_annexb, size_t cap, size_t *out_annexb_len)
{
	if (data == NULL || len < 23u) {
		return false;
	}
	*out_nal_len_size = (uint8_t)((data[21] & 0x03u) + 1u);
	if (*out_nal_len_size == 3u) {
		return false;
	}
	uint8_t num_arrays = data[22];
	size_t off = 23u;
	size_t out_len = 0;
	for (uint8_t a = 0; a < num_arrays; a++) {
		if (off + 3u > len) {
			return false;
		}
		uint16_t num_nalus = (uint16_t)(((uint16_t)data[off + 1u] << 8) | data[off + 2u]);
		off += 3u;
		for (uint16_t i = 0; i < num_nalus; i++) {
			if (off + 2u > len) {
				return false;
			}
			uint16_t nlen = (uint16_t)(((uint16_t)data[off] << 8) | data[off + 1u]);
			off += 2u;
			if (off + nlen > len || !iris_append_annexb_nal(out_annexb, cap, &out_len, data + off, nlen)) {
				return false;
			}
			off += nlen;
		}
	}
	*out_annexb_len = out_len;
	return true;
}

static bool
iris_convert_sample_to_annexb(const uint8_t *src, size_t src_len, uint8_t nal_len_size,
    const uint8_t *prefix, size_t prefix_len, uint8_t *dst, size_t dst_cap, size_t *out_len)
{
	if (src == NULL || src_len == 0 || (nal_len_size != 1u && nal_len_size != 2u && nal_len_size != 4u)) {
		return false;
	}
	if (prefix_len > dst_cap) {
		return false;
	}
	size_t w = 0;
	if (prefix != NULL && prefix_len > 0) {
		if (dst != NULL) {
			memcpy(dst, prefix, prefix_len);
		}
		w = prefix_len;
	}
	size_t off = 0;
	size_t nal_count = 0;
	while (off < src_len) {
		if (off + nal_len_size > src_len) {
			return false;
		}
		uint32_t nlen = 0;
		for (uint8_t b = 0; b < nal_len_size; b++) {
			nlen = (nlen << 8) | src[off + b];
		}
		off += nal_len_size;
		if (nlen == 0 || off + nlen > src_len) {
			return false;
		}
		if (!iris_append_annexb_nal(dst, dst_cap, &w, src + off, nlen)) {
			return false;
		}
		off += nlen;
		nal_count++;
	}
	if (nal_count == 0) {
		return false;
	}
	*out_len = w;
	return true;
}

static bool
iris_pending_push(struct iris_vt_decoder *dec, uint64_t tag, VTDecodeFrameRef frame_ref)
{
	for (uint32_t i = 0; i < IRIS_VT_PENDING_MAX; i++) {
		if (!dec->pending[i].in_use) {
			dec->pending[i].in_use = true;
			dec->pending[i].tag = tag;
			dec->pending[i].frame_ref = frame_ref;
			return true;
		}
	}
	return false;
}

static VTDecodeFrameRef
iris_pending_pop(struct iris_vt_decoder *dec, uint64_t tag)
{
	if (tag == 0) return NULL;
	for (uint32_t i = 0; i < IRIS_VT_PENDING_MAX; i++) {
		if (dec->pending[i].in_use && dec->pending[i].tag == tag) {
			VTDecodeFrameRef ref = dec->pending[i].frame_ref;
			memset(&dec->pending[i], 0, sizeof(dec->pending[i]));
			return ref;
		}
	}
	return NULL;
}

static bool
iris_pending_any(const struct iris_vt_decoder *dec)
{
	for (uint32_t i = 0; i < IRIS_VT_PENDING_MAX; i++) {
		if (dec->pending[i].in_use) return true;
	}
	return false;
}

static void
iris_pending_abort_all(struct iris_vt_decoder *dec, OSStatus err_status)
{
	for (uint32_t i = 0; i < IRIS_VT_PENDING_MAX; i++) {
		if (dec->pending[i].in_use) {
			VTDecodeFrameRef ref = dec->pending[i].frame_ref;
			if (dec->session != NULL && ref != NULL) {
				static uint32_t aborts_said;
				if (aborts_said++ < 64u) {
					iris_plugin_log("iris_vt[%d]: the tag %llu is given back with %d (the frame %p): its picture is never shown\n", getpid(),
						(unsigned long long)dec->pending[i].tag, (int)err_status, ref);
				}
			}
			memset(&dec->pending[i], 0, sizeof(dec->pending[i]));
			if (dec->session != NULL && ref != NULL) {
				(void)VTDecoderSessionEmitDecodedFrame(dec->session, ref,
				    err_status, kVTDecodeInfo_FrameDropped, NULL);
			}
		}
	}
}

static bool iris_sample_is_sync(CMSampleBufferRef sample_buf);

/* (2026-12-20) AV1 in software, by dav1d: the decoder's own functions, which the hardware's ways call at their hooks; where dav1d is
 * not linked in (IRIS_VT_DAV1D not defined), no frame is the software's and each hook is nothing */
#ifdef IRIS_VT_DAV1D
#include "videotoolbox_iris_sw.inc"
#else
#define iris_sw_close(dec)                       ((void)(dec))
#define iris_sw_open_Locked(dec)                  (kVTVideoDecoderMalfunctionErr)
#define iris_sw_decode_Locked(dec, ref, sample)  (kVTVideoDecoderMalfunctionErr)
#define iris_sw_finish_Locked(dec)               (noErr)
#endif

static void
iris_close_hw_session(struct iris_vt_decoder *dec)
{
	iris_sw_close(dec);
	iris_pending_abort_all(dec, kVTVideoDecoderMalfunctionErr);
	if (dec->fd >= 0 && dec->session_id != 0) {
		uint32_t sid = dec->session_id;
		(void)iris_sys_ioctl(dec->fd, IRIS_IOC_CLOSE_SESSION, &sid);
		dec->session_id = 0;
	}
	if (dec->fd >= 0) {
		(void)iris_sys_close(dec->fd);
		dec->fd = -1;
	}
	if (dec->own_pool != NULL) {
		CVPixelBufferPoolRelease(dec->own_pool);
		dec->own_pool = NULL;
	}
	dec->session = NULL;
	dec->sent_params = false;
}

static OSStatus
iris_vt_invalidate(CFTypeRef obj)
{
	struct iris_vt_decoder *dec = (struct iris_vt_decoder *)CMBaseObjectGetDerivedStorage(obj);
	if (dec == NULL) {
		return noErr;
	}
	if (dec->lock_init) {
		pthread_mutex_lock(&dec->lock);
	}
	iris_close_hw_session(dec);
	if (dec->lock_init) {
		pthread_mutex_unlock(&dec->lock);
	}
	return noErr;
}

static void
iris_vt_finalize(CFTypeRef obj)
{
	struct iris_vt_decoder *dec = (struct iris_vt_decoder *)CMBaseObjectGetDerivedStorage(obj);
	if (dec == NULL) {
		return;
	}
	iris_close_hw_session(dec);
	free(dec->param_annexb);
	dec->param_annexb = NULL;
	free(dec->annexb_buf);
	dec->annexb_buf = NULL;
	if (dec->lock_init) {
		pthread_mutex_destroy(&dec->lock);
		dec->lock_init = false;
	}
}

static CFStringRef
iris_vt_copy_debug_description(CFTypeRef obj)
{
	struct iris_vt_decoder *dec = (struct iris_vt_decoder *)CMBaseObjectGetDerivedStorage(obj);
	return CFStringCreateWithFormat(kCFAllocatorDefault, NULL,
	    CFSTR("<HakiosIrisDecoder %p sid=%u %ux%u>"), dec,
	    dec ? dec->session_id : 0u, dec ? dec->width : 0u, dec ? dec->height : 0u);
}

static OSStatus
iris_vt_copy_property(CFTypeRef obj, CFStringRef key, CFAllocatorRef allocator, void *out_val)
{
	(void)obj;
	(void)allocator;
	if (key == NULL || out_val == NULL) {
		return paramErr;
	}
	if (CFEqual(key, CFSTR("UsingHardwareAcceleratedVideoDecoder")) ||
	    CFEqual(key, CFSTR("IsHardwareAccelerated"))) {
		*(CFTypeRef *)out_val = CFRetain(kCFBooleanTrue);
		return noErr;
	}
	if (CFEqual(key, CFSTR("RealTime")) ||
	    CFEqual(key, CFSTR("AllowFrameReordering"))) {
		*(CFTypeRef *)out_val = CFRetain(kCFBooleanTrue);
		return noErr;
	}
	return IRIS_CM_PROP_NOT_FOUND;
}

static OSStatus
iris_vt_set_property(CFTypeRef obj, CFStringRef key, CFTypeRef val)
{
	(void)obj;
	(void)val;
	if (key == NULL) {
		return paramErr;
	}
	if (CFEqual(key, CFSTR("RealTime")) ||
	    CFEqual(key, CFSTR("MaximizePowerEfficiency")) ||
	    CFEqual(key, CFSTR("AllowFrameReordering")) ||
	    CFEqual(key, CFSTR("ThreadCount")) ||
	    CFEqual(key, CFSTR("ReducedResolutionDecode"))) {
		return noErr;
	}
	return IRIS_CM_PROP_NOT_SUPPORTED;
}

static OSStatus
iris_vt_copy_supported_properties(CFTypeRef decoder, CFDictionaryRef *out_props)
{
	(void)decoder;
	if (out_props == NULL) {
		return paramErr;
	}
	CFDictionaryRef empty = CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0,
	    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const void *keys[] = {
		CFSTR("UsingHardwareAcceleratedVideoDecoder"),
		CFSTR("RealTime"),
		CFSTR("MaximizePowerEfficiency"),
		CFSTR("AllowFrameReordering"),
	};
	const void *vals[] = { empty, empty, empty, empty };
	*out_props = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 4,
	    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	if (empty != NULL) {
		CFRelease(empty);
	}
	return *out_props != NULL ? noErr : memFullErr;
}

/* Whether OBUs with their sizes lie here, one after another, to the end: a header without the forbidden bit, of a type, with
 * the size's flag; then the extension's byte if it has one; then the size in as few bytes as it takes (seven bits each). */
static bool
iris_obus_walk(const uint8_t *p, size_t len)
{
	size_t at = 0u;
	while (at < len) {
		uint8_t head = p[at];
		if ((head & 0x80u) != 0u || (head >> 3) == 0u || (head & 2u) == 0u) {
			return false;
		}
		size_t q = at + 1u + ((head >> 2) & 1u), size = 0u;
		unsigned shift = 0u;
		bool ended = false;
		while (q < len && shift < 32u) {
			size |= (size_t)(p[q] & 0x7fu) << shift;
			if ((p[q] & 0x80u) == 0u) {
				q++;
				ended = true;
				break;
			}
			q++;
			shift += 7u;
		}
		if (!ended || size == 0u || q + size > len) {
			return false;
		}
		at = q + size;
	}
	return true;
}

/*
 * AV1's 'av1C' (AV1CodecConfigurationRecord): a marker and a version (0x81), the sequence profile and the level, the byte of the
 * tier, the bit depth (high_bitdepth, twelve_bit), monochrome and the subsampling, a byte of the presentation delay, then the
 * configuration OBUs -- with their sizes -- and their length in sixteen bits. ffmpeg's muxer (movenc.c) leaves the length
 * out: the OBUs follow the four bytes directly, and are found by walking them to the record's end. The OBUs are copied whole
 * (they are the stream's sequence header, as a rule), the bit depth read (8, 10 or 12). The hardware makes no picture of a stream of
 * one plane (monochrome); dav1d does (2026-12-20), to which allow_mono says yes: out_obus may be NULL then, for the depth only.
 */
static bool
iris_parse_av1c(const uint8_t *data, size_t len, bool allow_mono, uint8_t *out_obus, size_t cap, size_t *out_len, uint8_t *out_depth)
{
	/* (the third byte: the tier, high_bitdepth, twelve_bit, monochrome, the subsampling's x and y, the position: the bits 7 to 0 -- the
	 * reference port read each one place further down, and took a film of ten bits for one of eight: run 818, 2026-12-20) */
	if (data == NULL || len < 4u || data[0] != 0x81u || (!allow_mono && ((data[2] >> 4) & 1u) != 0u)) {
		return false;                     /* (not the record as it is written, or monochrome where no picture of one plane is made) */
	}
	*out_depth = ((data[2] >> 6) & 1u) == 0u ? 8u : ((data[2] >> 5) & 1u) != 0u ? 12u : 10u;
	const uint8_t *obus = NULL;
	size_t at = 4u;
	if (len >= 6u && 6u + (size_t)(((uint16_t)data[4] << 8) | data[5]) == len) {
		at = 6u;
		obus = data + 6u;                 /* the record's own word of the length */
	} else {
		/* no length that fits: the OBUs from each place a record could have them at, if they walk to its end */
		for (size_t first = 4u; first < 7u && first < len; first++) {
			if (iris_obus_walk(data + first, len - first)) {
				obus = data + first;
				at = first;
				break;
			}
		}
	}
	if (obus == NULL || (out_obus != NULL && len - at > cap)) {
		return false;
	}
	if (out_obus != NULL) {
		memcpy(out_obus, obus, len - at);
	}
	*out_len = len - at;
	return true;
}

/* VP9's 'vpcC' (VPCodecConfigurationRecord, version 1.0): the profile, the level, then four bits of the bit depth and three
 * of the subsampling: the depth is read (8, 10 or 12); the frames carry their own headers. */
static bool
iris_parse_vpcc(const uint8_t *data, size_t len, uint8_t *out_depth)
{
	if (data == NULL || len < 12u || data[0] != 1u || (data[1] & 0x7fu) != 0u) {
		return false;
	}
	uint8_t depth = data[4] >> 4, subsampling = data[4] & 7u;
	if ((depth != 8u && depth != 10u && depth != 12u) || subsampling == 3u) {
		return false;
	}
	*out_depth = depth;
	return true;
}

/* The stream's configuration record: the 'avcC', the 'hvcC', the 'av1C' or the 'vpcC' of the format description. */
static CFDataRef
iris_codec_config(CMFormatDescriptionRef format, uint32_t codec)
{
	CFDictionaryRef atoms = (CFDictionaryRef)CMFormatDescriptionGetExtension(format,
		kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms);
	return atoms == NULL ? NULL : (CFDataRef)CFDictionaryGetValue(atoms,
	    codec == IRIS_CODEC_H264 ? CFSTR("avcC") : codec == IRIS_CODEC_HEVC ? CFSTR("hvcC") : codec == IRIS_CODEC_AV1 ? CFSTR("av1C") :
	    codec == IRIS_CODEC_VP9 ? CFSTR("vpcC") : NULL);
}

/* The bit depth hvcC tells (bytes 17 and 18, the low three bits: bitDepthLumaMinus8 and bitDepthChromaMinus8): 8
 * and 10 are taken; without a record it is 8, and the firmware's word of the stream at its port settings
 * change decides. */
static bool
iris_hevc_bit_depth(CFDataRef config, uint8_t *out_depth)
{
	*out_depth = 8u;
	if (config == NULL || CFDataGetLength(config) < 23) return true;
	const uint8_t *p = CFDataGetBytePtr(config);
	if (p[0] != 1) return true;
	uint8_t luma = p[17] & 7u, chroma = p[18] & 7u;
	if (luma == 0u && chroma == 0u) return true;
	if (luma == 2u && chroma == 2u) {
		*out_depth = 10u;
		return true;
	}
	return false;
}

static OSStatus
iris_configure_session_Locked(struct iris_vt_decoder *dec, VTDecoderSessionRef session,
    CMVideoFormatDescriptionRef format_desc)
{
	if (session == NULL || format_desc == NULL) {
		return paramErr;
	}
	CMVideoDimensions dims = CMVideoFormatDescriptionGetDimensions(format_desc);
	if (dims.width < 64 || dims.height < 64 || dims.width > 4096 || dims.height > 4096) {
		return kVTVideoDecoderUnsupportedDataFormatErr;
	}

	/* HEVC Main 10's pictures are two bytes a sample (the driver gives them as P010: 'x420'); a depth that is
	 * neither 8 nor 10 is not taken, that VideoToolbox looks for another decoder (the K90 port's) */
	uint8_t bit_depth = 8u;
	if (dec->iris_codec == IRIS_CODEC_HEVC &&
		!iris_hevc_bit_depth(iris_codec_config(format_desc, dec->iris_codec), &bit_depth)) {
		return kVTVideoDecoderUnsupportedDataFormatErr;
	}
	/* VP9's and AV1's: of the bit depth their records say -- twelve bits are not decoded here, nor is a picture of
	 * one plane (the AV1 record is read after param_annexb is made, below) */
	if (dec->iris_codec == IRIS_CODEC_VP9) {
		CFDataRef vpcC = iris_codec_config(format_desc, dec->iris_codec);
		if (vpcC != NULL && !iris_parse_vpcc(CFDataGetBytePtr(vpcC), (size_t)CFDataGetLength(vpcC), &bit_depth)) {
			return kVTVideoDecoderUnsupportedDataFormatErr;
		}
	}

	if (dec->param_annexb == NULL) {
		dec->param_annexb = (uint8_t *)malloc(IRIS_VT_PARAM_CAP);
		if (dec->param_annexb == NULL) {
			return memFullErr;
		}
	}
	dec->param_annexb_len = 0;
	dec->nal_len_size = 4u;

	/* AV1's 'av1C': its OBUs (the sequence header, as a rule) are the prefix of the first sample and of each sync sample's
	 * (param_annexb is that, as it is H.264's parameter sets), and its bit depth is the pictures' */
	if (dec->iris_codec == IRIS_CODEC_AV1) {
		CFDataRef av1C = iris_codec_config(format_desc, dec->iris_codec);
		if (av1C != NULL &&
		    !iris_parse_av1c(CFDataGetBytePtr(av1C), (size_t)CFDataGetLength(av1C), dec->software, dec->param_annexb, IRIS_VT_PARAM_CAP,
		    &dec->param_annexb_len, &bit_depth)) {
			return kVTVideoDecoderUnsupportedDataFormatErr;
		}
		if (bit_depth != 8u && bit_depth != 10u) {
			return kVTVideoDecoderUnsupportedDataFormatErr;   /* (twelve: no pixel format of Apple's has them in two planes) */
		}
	}

	CFDictionaryRef atoms = (CFDictionaryRef)CMFormatDescriptionGetExtension(format_desc,
	    kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms);
	if (atoms != NULL) {
		CFDataRef cfg = (CFDataRef)CFDictionaryGetValue(atoms,
		    dec->iris_codec == IRIS_CODEC_H264 ? CFSTR("avcC") : CFSTR("hvcC"));
		if (cfg != NULL) {
			const uint8_t *ptr = CFDataGetBytePtr(cfg);
			size_t len = (size_t)CFDataGetLength(cfg);
			bool ok = (dec->iris_codec == IRIS_CODEC_H264) ?
			    iris_parse_avcc(ptr, len, &dec->nal_len_size, dec->param_annexb, IRIS_VT_PARAM_CAP, &dec->param_annexb_len) :
			    iris_parse_hvcc(ptr, len, &dec->nal_len_size, dec->param_annexb, IRIS_VT_PARAM_CAP, &dec->param_annexb_len);
			if (!ok) {
				return kVTVideoDecoderBadDataErr;
			}
		}
	}

	if (dec->annexb_buf == NULL) {
		dec->annexb_cap = 512u * 1024u;
		dec->annexb_buf = (uint8_t *)malloc(dec->annexb_cap);
		if (dec->annexb_buf == NULL) {
			return memFullErr;
		}
	}

	iris_close_hw_session(dec);
	if (dec->software) {
		/* (2026-12-20) AV1 by dav1d: no hardware session is opened; the attributes made below are the pictures' (videotoolbox_iris_sw.inc) */
		if (iris_sw_open_Locked(dec) != noErr) {
			return kVTVideoDecoderMalfunctionErr;
		}
	} else {
		dec->fd = iris_sys_open("/dev/hakios-iris", O_RDWR | O_CLOEXEC);
		if (dec->fd < 0) {
			return kVTVideoDecoderMalfunctionErr;
		}

		struct iris_session_params sp = {
			.codec_type = dec->iris_codec,
			.width = (uint32_t)dims.width,
			.height = (uint32_t)dims.height,
			.session_id = 0,
		};
		if (iris_sys_ioctl(dec->fd, IRIS_IOC_OPEN_SESSION, &sp) != 0 || sp.session_id == 0) {
			iris_close_hw_session(dec);
			return kVTVideoDecoderMalfunctionErr;
		}

		dec->session_id = sp.session_id;
	}
	dec->width = (uint32_t)dims.width;
	dec->height = (uint32_t)dims.height;
	dec->bit_depth = bit_depth;
	dec->sent_params = false;
	dec->session = session;
	dec->ioctl_error_reported = false;
	if (dec->software) {
		/* (2026-12-20) what the session's pixel buffers are, and so what dav1d's pictures are packed into */
		const OSType format = bit_depth == 10u ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;

		iris_plugin_log("iris_vt[%d]: the session's pictures: %u x %u of %u bits, '%c%c%c%c', packed from dav1d's\n", getpid(),
		    (unsigned)dec->width, (unsigned)dec->height, (unsigned)dec->bit_depth, (int)((format >> 24) & 0xff), (int)((format >> 16) & 0xff),
		    (int)((format >> 8) & 0xff), (int)(format & 0xff));
	}

	int32_t fmt_val = (bit_depth == 10u) ?
		(int32_t)kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange :
		(int32_t)kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
	int32_t w_val = dims.width;
	int32_t h_val = dims.height;
	CFNumberRef cf_fmt = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &fmt_val);
	CFNumberRef cf_w = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &w_val);
	CFNumberRef cf_h = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &h_val);
	CFDictionaryRef iosurf_props = CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0,
	    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const void *pkeys[] = {
		kCVPixelBufferPixelFormatTypeKey,
		kCVPixelBufferWidthKey,
		kCVPixelBufferHeightKey,
		kCVPixelBufferIOSurfacePropertiesKey,
		kCVPixelBufferPoolMinimumBufferCountKey,
		kCVPixelBufferPoolAllocationThresholdKey,
	};
	const void *pvals[] = { cf_fmt, cf_w, cf_h, iosurf_props, NULL, NULL };
	size_t pcount = 4;

	/* (an experiment, 2026-12-10: patch-vt-plugin-9.py) a file /hakios/etc/iris-vt-pool-limit has the session's pool of pixel
	 * buffers bounded: the least IRIS_VT_POOL_LEAST kept, IRIS_VT_POOL_MOST out at once */
	#define IRIS_VT_POOL_LEAST 6
	#define IRIS_VT_POOL_MOST 32
	#define IRIS_VT_POOL_WAIT_MS 60

	/* (patch-vt-plugin-11.py) while IRIS_VT_HELD_MOST surfaces of the pictures' height or more are held by others, the next
	 * picture waits IRIS_VT_HELD_WAIT_MS at most; past that it is dropped */
	#define IRIS_VT_HELD_MOST 40      /* (patch-vt-plugin-12.py: 16 was the window server's own at a film's start, and the
	                                * drops never ended: the guard held the film itself -- runs 414, 432, 434) */
	#define IRIS_VT_HELD_WAIT_MS 40
	int pool_limit_fd = iris_sys_open("/hakios/etc/iris-vt-pool-limit", O_RDONLY | O_CLOEXEC);

	if (pool_limit_fd >= 0) {
		(void)iris_sys_close(pool_limit_fd);
		int32_t least = IRIS_VT_POOL_LEAST, most = IRIS_VT_POOL_MOST;

		pvals[4] = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &least);
		pvals[5] = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &most);
		if (pvals[4] != NULL && pvals[5] != NULL) {
			pcount = 6;
			iris_plugin_log("iris_vt[%d]: the session's pool of pixel buffers is bounded: %d kept, %d out at once (iris-vt-pool-limit)\n",
				getpid(), (int)least, (int)most);
		}
	}
	CFDictionaryRef pb_attrs = CFDictionaryCreate(kCFAllocatorDefault, pkeys, pvals, pcount,
	    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	/* (an experiment, 2026-12-10: patch-vt-plugin-8.py) a file /hakios/etc/iris-vt-session-attrs has the session keep
	 * the pixel buffer attributes VideoToolbox resolved for it; without the file the plug-in's four keys are set, as before.
	 * The destination's and the resolved ones are said once. */
	static bool attributes_said;

	if (!attributes_said) {
		attributes_said = true;
		iris_plugin_log("iris_vt[%d]: the destination pixel buffer attributes of the session:\n", getpid());
		iris_plugin_say_cf(VTDecoderSessionGetDestinationPixelBufferAttributes(session));
	}
	OSStatus attr_err = noErr;
	int attributes_fd = iris_sys_open("/hakios/etc/iris-vt-session-attrs", O_RDONLY | O_CLOEXEC);

	if (attributes_fd < 0) {
		attr_err = VTDecoderSessionSetPixelBufferAttributes(session, pb_attrs);
	} else {
		(void)iris_sys_close(attributes_fd);
	}
	{
		CFDictionaryRef resolved = NULL;

		iris_plugin_log("iris_vt[%d]: the resolved pixel buffer attributes of the session (%s):\n", getpid(),
			attributes_fd < 0 ? "the plug-in's are set" : "kept as VideoToolbox resolved them: iris-vt-session-attrs");
		static iris_copy_resolved_t copy_resolved;

		if (copy_resolved == NULL) {
			*(void **)&copy_resolved = dlsym(RTLD_DEFAULT, "VTDecoderSessionCopyResolvedPixelBufferAttributes");
		}
		if (copy_resolved != NULL && copy_resolved(session, NULL, &resolved) == noErr && resolved != NULL) {
			iris_plugin_say_cf(resolved);
			CFRelease(resolved);
		}
	}
	if (attr_err == noErr) {
		int own_fd = iris_sys_open("/hakios/etc/iris-vt-own-pool", O_RDONLY | O_CLOEXEC);

		if (own_fd >= 0) {
			int32_t least = IRIS_VT_POOL_LEAST, most = IRIS_VT_POOL_MOST;
			CFNumberRef cf_least = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &least);
			CFNumberRef cf_most = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &most);
			const void *qkeys[] = { kCVPixelBufferPoolMinimumBufferCountKey, kCVPixelBufferPoolAllocationThresholdKey };
			const void *qvals[] = { cf_least, cf_most };
			CFDictionaryRef pool_attrs = cf_least != NULL && cf_most != NULL ?
				CFDictionaryCreate(kCFAllocatorDefault, qkeys, qvals, 2, &kCFTypeDictionaryKeyCallBacks,
					&kCFTypeDictionaryValueCallBacks) : NULL;

			(void)iris_sys_close(own_fd);
			CVReturn made = pool_attrs != NULL ? CVPixelBufferPoolCreate(kCFAllocatorDefault, pool_attrs, pb_attrs, &dec->own_pool) :
				memFullErr;

			iris_plugin_log("iris_vt[%d]: a pool of the plug-in's for the session: %d kept, %d out at once -- VideoToolbox's CoreVideo answered %d (iris-vt-own-pool)\n",
				getpid(), (int)least, (int)most, (int)made);
			if (made != kCVReturnSuccess) attr_err = made;
			if (pool_attrs) CFRelease(pool_attrs);
			if (cf_least) CFRelease(cf_least);
			if (cf_most) CFRelease(cf_most);
		}
	}
	if (pb_attrs) CFRelease(pb_attrs);
	if (iosurf_props) CFRelease(iosurf_props);
	if (cf_h) CFRelease(cf_h);
	if (cf_w) CFRelease(cf_w);
	if (cf_fmt) CFRelease(cf_fmt);
	if (pvals[4]) CFRelease(pvals[4]);
	if (pvals[5]) CFRelease(pvals[5]);
	return attr_err;
}

static OSStatus
iris_vt_start_session(CFTypeRef decoder, VTDecoderSessionRef session, CMVideoFormatDescriptionRef format_desc)
{
	iris_plugin_log("iris_vt[%d]: start decoder=%p session=%p format=%p\n",
	    getpid(), decoder, (void *)session, format_desc);
	struct iris_vt_decoder *dec = (struct iris_vt_decoder *)CMBaseObjectGetDerivedStorage(decoder);
	if (dec == NULL) {
		return paramErr;
	}
	pthread_mutex_lock(&dec->lock);
	OSStatus status = iris_configure_session_Locked(dec, session, format_desc);
	iris_plugin_log("iris_vt[%d]: start result=%d session_id=%u\n",
	    getpid(), (int)status, dec->session_id);
	pthread_mutex_unlock(&dec->lock);
	return status;
}

static OSStatus
iris_vt_reset_format(CFTypeRef decoder, VTDecoderSessionRef session, CMVideoFormatDescriptionRef format_desc)
{
	return iris_vt_start_session(decoder, session, format_desc);
}

static Boolean
iris_vt_can_accept_format(CFTypeRef decoder, CMFormatDescriptionRef new_format)
{
	struct iris_vt_decoder *dec = (struct iris_vt_decoder *)CMBaseObjectGetDerivedStorage(decoder);
	if (dec == NULL || new_format == NULL) {
		return false;
	}
	if (CMFormatDescriptionGetMediaSubType(new_format) != dec->codec) {
		return false;
	}
	uint8_t new_depth = 8u;
	if (dec->iris_codec == IRIS_CODEC_HEVC &&
		(!iris_hevc_bit_depth(iris_codec_config(new_format, dec->iris_codec), &new_depth) ||
		new_depth != dec->bit_depth)) {
		return false;
	}
	if (dec->software && dec->iris_codec == IRIS_CODEC_AV1) {
		/* (2026-12-20) the session's pixel buffers are of the depth it began with: a record of another depth is not accepted */
		uint8_t new_av1_depth = 8u;
		CFDataRef av1C = iris_codec_config(new_format, dec->iris_codec);

		if (av1C != NULL && !iris_parse_av1c(CFDataGetBytePtr(av1C), (size_t)CFDataGetLength(av1C), true, NULL, 0,
		    &(size_t){ 0 }, &new_av1_depth)) {
			return false;
		}
		if (new_av1_depth != dec->bit_depth) {
			return false;
		}
	}
	CMVideoDimensions dims = CMVideoFormatDescriptionGetDimensions((CMVideoFormatDescriptionRef)new_format);
	return (uint32_t)dims.width == dec->width && (uint32_t)dims.height == dec->height;
}

static OSStatus
iris_run_decode_step_Locked(struct iris_vt_decoder *dec, VTDecodeFrameRef alloc_frame_ref,
    const uint8_t *annexb, uint32_t annexb_len, uint64_t in_tag, uint32_t mode_flags, bool *out_emitted)
{
	*out_emitted = false;
	if (mode_flags == 0) {
		/* (patch-vt-plugin-11.py) While too many of this session's pictures are out -- held by the player, by the window server, by
		 * the kernel for the GPU -- the next one is held back, IRIS_VT_HELD_WAIT_MS at most; past that the picture is dropped,
		 * said to VideoToolbox as dropped and not as failed. (VideoToolbox's pool gives a surface back only when nobody
		 * holds it, and makes a new one for every picture meanwhile: runs 403 to 410.) A kernel without the word: on at once. */
		struct iris_held held;
		uint32_t waited_ms = 0;

		for (;;) {
			memset(&held, 0, sizeof(held));
			held.height = dec->height;
			if (iris_sys_ioctl(dec->fd, IRIS_IOC_HELD, &held) != 0 || held.count < IRIS_VT_HELD_MOST ||
				waited_ms >= IRIS_VT_HELD_WAIT_MS) {
				break;
			}
			usleep(2000);
			waited_ms += 2;
		}
		if (waited_ms >= IRIS_VT_HELD_WAIT_MS) {
			(void)iris_pending_pop(dec, in_tag);
			(void)VTDecoderSessionEmitDecodedFrame(dec->session, alloc_frame_ref, noErr, kVTDecodeInfo_FrameDropped, NULL);
			if (dec->held_said++ < 16u) {
				iris_plugin_log("iris_vt[%d]: the picture of the tag %llu is dropped: %u of the session's surfaces were still held by others after %u ms\n",
					getpid(), (unsigned long long)in_tag, (unsigned)held.count, (unsigned)waited_ms);
			}
			return noErr;
		}
	}
	CVPixelBufferRef pixbuf = NULL;
	OSStatus status;

	if (dec->own_pool == NULL) {
		status = VTDecoderSessionCreatePixelBuffer(dec->session, alloc_frame_ref, &pixbuf);
	} else {
		/* (an experiment, 2026-12-10: patch-vt-plugin-10.py) from the plug-in's pool; while every buffer is out, IRIS_VT_POOL_WAIT_MS is
		 * waited for one to come back, then the picture is said undone for that (the player drops it) */
		uint32_t waited_ms = 0;

		for (;;) {
			status = CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, dec->own_pool, &pixbuf);
			if (status != kCVReturnWouldExceedAllocationThreshold || waited_ms >= IRIS_VT_POOL_WAIT_MS) {
				break;
			}
			usleep(2000);
			waited_ms += 2;
		}
	}
	if (status != noErr || pixbuf == NULL) {
		if (dec->errors_said++ < 8u) {
			iris_plugin_log("iris_vt[%d]: VideoToolbox gives no pixel buffer for a picture (frame %p): %d\n",
				getpid(), alloc_frame_ref, (int)status);
		}
		return status != noErr ? status : kVTVideoDecoderMalfunctionErr;
	}
	{
		/* (a diagnostic, 2026-12-10: patch-vt-plugin-8.py) the first two pixel buffers of VideoToolbox's: what they are */
		static uint32_t buffers_said;

		if (buffers_said++ < 2u) {
			OSType format = CVPixelBufferGetPixelFormatType(pixbuf);

			iris_plugin_log("iris_vt[%d]: a pixel buffer of VideoToolbox's: '%c%c%c%c', %zd x %zd, %zd planes, %zd and %zd a row\n", getpid(),
				(int)((format >> 24) & 0xff), (int)((format >> 16) & 0xff), (int)((format >> 8) & 0xff), (int)(format & 0xff),
				CVPixelBufferGetWidth(pixbuf), CVPixelBufferGetHeight(pixbuf), CVPixelBufferGetPlaneCount(pixbuf),
				CVPixelBufferGetBytesPerRowOfPlane(pixbuf, 0), CVPixelBufferGetPlaneCount(pixbuf) > 0 ?
					CVPixelBufferGetBytesPerRowOfPlane(pixbuf, 1) : CVPixelBufferGetBytesPerRow(pixbuf));
		}
	}
	CVReturn locked = CVPixelBufferLockBaseAddress(pixbuf, 0);
	if (locked != kCVReturnSuccess) {
		if (dec->errors_said++ < 8u) {
			iris_plugin_log("iris_vt[%d]: a picture's pixel buffer is not locked: %d\n", getpid(), (int)locked);
		}
		CFRelease(pixbuf);
		return kVTVideoDecoderMalfunctionErr;
	}

	struct iris_decode_frame req;
	memset(&req, 0, sizeof(req));
	req.session_id = dec->session_id;
	req.input_user_addr = (uint64_t)(uintptr_t)annexb;
	req.input_len = annexb_len;
	req.in_tag = in_tag;
	req.out_user_y = (uint64_t)(uintptr_t)CVPixelBufferGetBaseAddressOfPlane(pixbuf, 0);
	req.out_user_uv = (uint64_t)(uintptr_t)CVPixelBufferGetBaseAddressOfPlane(pixbuf, 1);
	req.out_stride = (uint32_t)CVPixelBufferGetBytesPerRowOfPlane(pixbuf, 0);
	req.flags = mode_flags;

	int rc = iris_sys_ioctl(dec->fd, IRIS_IOC_DECODE_FRAME, &req);
	/* CoreVideo cleanup may change errno before the failed ioctl is reported. */
	int ioctl_error = rc != 0 ? errno : 0;
	{
		/* (a diagnostic, 2026-12-10: patch-vt-plugin-5.py) what the kernel answers a step, the first eighty */
		static uint32_t steps_said;
		uint64_t step_begun = iris_now_ns();
		if (steps_said++ < 200u) {
			uint64_t step_end = iris_now_ns();
			iris_plugin_log("iris_vt[%d]: step at %llu.%03llu: the mode %#x, the tag %llu given (%u bytes) -- the flags %#x, the tag %llu back (rc %d), the kernel took %lld ms\n",
				getpid(), (unsigned long long)(step_end / 1000000000ull), (unsigned long long)((step_end / 1000000ull) % 1000ull),
				(unsigned)mode_flags, (unsigned long long)in_tag, annexb_len, (unsigned)req.flags,
				(unsigned long long)req.out_tag, rc, (long long)((step_end - step_begun) / 1000000ull));
		}
	}
	CVPixelBufferUnlockBaseAddress(pixbuf, 0);
	if (rc != 0) {
		if (!dec->ioctl_error_reported) {
			dec->ioctl_error_reported = true;
			iris_plugin_log("iris_vt[%d]: decode ioctl failed sid=%u mode=0x%x tag=%llu bytes=%u errno=%d\n",
			    getpid(), dec->session_id, mode_flags, (unsigned long long)in_tag, annexb_len, ioctl_error);
		}
		CFRelease(pixbuf);
		return ioctl_error == EOPNOTSUPP ? kVTVideoDecoderUnsupportedDataFormatErr : kVTVideoDecoderBadDataErr;
	}

	bool decoded = (req.flags & IRIS_FRAME_DECODED) != 0;
	bool corrupt = (req.flags & IRIS_FRAME_CORRUPT) != 0;
	if (decoded || corrupt) {
		if (decoded && corrupt) {
			if (dec->errors_said++ < 16u) {
				iris_plugin_log("iris_vt[%d]: a picture both decoded and damaged (tag %llu, flags %#x)\n", getpid(),
					(unsigned long long)req.out_tag, req.flags);
			}
			CFRelease(pixbuf);
			return kVTVideoDecoderMalfunctionErr;
		}
		VTDecodeFrameRef target_ref = iris_pending_pop(dec, req.out_tag);
		if (target_ref == NULL) {
			iris_plugin_log("iris_vt[%d]: unmatched output sid=%u tag=%llu flags=0x%x\n",
			    getpid(), dec->session_id, (unsigned long long)req.out_tag, req.flags);
			CFRelease(pixbuf);
			return kVTVideoDecoderMalfunctionErr;
		}
		/* A damaged delayed output completes its own token; other pending inputs remain valid. */
		status = VTDecoderSessionEmitDecodedFrame(dec->session, target_ref,
		    corrupt ? kVTVideoDecoderBadDataErr : noErr,
		    corrupt ? kVTDecodeInfo_FrameDropped : 0, corrupt ? NULL : pixbuf);
		*out_emitted = true;
		if (status != noErr && dec->errors_said++ < 16u) {
			iris_plugin_log("iris_vt[%d]: VideoToolbox does not take the picture of tag %llu (the frame %p, %s): %d\n", getpid(),
				(unsigned long long)req.out_tag, target_ref, corrupt ? "damaged" : "decoded", (int)status);
		}
	}
	CFRelease(pixbuf);
	return status;
}

static bool
iris_sample_is_sync(CMSampleBufferRef sample_buf)
{
	CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample_buf, false);
	if (attachments == NULL || CFArrayGetCount(attachments) == 0) {
		return true;
	}
	CFDictionaryRef dict = (CFDictionaryRef)CFArrayGetValueAtIndex(attachments, 0);
	if (dict == NULL) {
		return true;
	}
	CFBooleanRef not_sync = (CFBooleanRef)CFDictionaryGetValue(dict, kCMSampleAttachmentKey_NotSync);
	return not_sync == NULL || !CFBooleanGetValue(not_sync);
}

static OSStatus
iris_vt_decode_frame_inner(CFTypeRef decoder, VTDecodeFrameRef frame_ref, CMSampleBufferRef sample_buf,
    VTDecodeFrameFlags decode_flags, VTDecodeInfoFlags *info_flags_out)
{
	(void)decode_flags;
	if (info_flags_out != NULL) {
		*info_flags_out = 0;
	}
	struct iris_vt_decoder *dec = (struct iris_vt_decoder *)CMBaseObjectGetDerivedStorage(decoder);
	if (dec == NULL || frame_ref == NULL) {
		return paramErr;
	}

	OSStatus status = noErr;
	pthread_mutex_lock(&dec->lock);
	if (sample_buf == NULL) {
		status = paramErr;
		goto failed;
	}
	CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample_buf);
	size_t sample_len = block != NULL ? CMBlockBufferGetDataLength(block) : 0;
	if (block == NULL || sample_len == 0 || sample_len > IRIS_VT_BITSTREAM_CAP) {
		status = kVTVideoDecoderBadDataErr;
		goto failed;
	}
	/* (2026-12-20) AV1 by dav1d: the sample is the software's; a failure goes out as the hardware's does */
	if (dec->software) {
		const uint64_t begun = iris_now_ns();

		status = iris_sw_decode_Locked(dec, frame_ref, sample_buf);
		const uint64_t took = iris_now_ns() - begun;

		dec->sw_decode_ns += took;
		if (took > dec->sw_decode_most) {
			dec->sw_decode_most = took;
		}
		if (status != noErr) {
			goto failed;
		}
		pthread_mutex_unlock(&dec->lock);
		return noErr;
	}
	if (dec->fd < 0 || dec->session_id == 0 || dec->session == NULL) {
		if (dec->errors_said++ < 16u) {
			iris_plugin_log("iris_vt[%d]: a decode call with no hardware session (fd %d, sid %u, session %p)\n", getpid(),
				dec->fd, dec->session_id, dec->session);
		}
		status = kVTVideoDecoderMalfunctionErr;
		goto failed;
	}
	if (dec->next_tag == 0) {
		iris_plugin_log("iris_vt[%d]: decode session_id=%u frame_token=%p bytes=%zu\n",
		    getpid(), dec->session_id, frame_ref, sample_len);
	}

	/* (the Annex-B buffer is grown after the sample is read, once its form is measured: below) */

	char *contig_ptr = NULL;
	size_t len_at_off = 0, total_len = 0;
	uint8_t *heap_copy = NULL;
	const uint8_t *raw_src = NULL;
	if (CMBlockBufferGetDataPointer(block, 0, &len_at_off, &total_len, &contig_ptr) == kCMBlockBufferNoErr &&
	    contig_ptr != NULL && len_at_off == sample_len) {
		raw_src = (const uint8_t *)contig_ptr;
	} else {
		heap_copy = (uint8_t *)malloc(sample_len);
		if (heap_copy == NULL) {
			status = memFullErr;
			goto failed;
		}
		if (CMBlockBufferCopyDataBytes(block, 0, sample_len, heap_copy) != kCMBlockBufferNoErr) {
			free(heap_copy);
			status = kVTVideoDecoderBadDataErr;
			goto failed;
		}
		raw_src = heap_copy;
	}

	bool prepend = !dec->sent_params || iris_sample_is_sync(sample_buf);
	size_t prefix_len = prepend ? dec->param_annexb_len : 0;
	size_t needed = sample_len + prefix_len;
	/* VP9's frame and AV1's temporal unit go as the sample has them, after AV1's sequence header where one is put before:
	 * nothing to turn */
	const bool as_is = dec->iris_codec == IRIS_CODEC_VP9 || dec->iris_codec == IRIS_CODEC_AV1;
	/* (with a length prefix of four bytes every NAL unit is as long as its start code makes it: nothing to measure) */
	if (needed > IRIS_VT_HFI_INPUT_LIMIT || (!as_is && dec->nal_len_size != 4u &&
	    !iris_convert_sample_to_annexb(raw_src, sample_len, dec->nal_len_size,
	        dec->param_annexb, prefix_len, NULL, IRIS_VT_HFI_INPUT_LIMIT, &needed))) {
		free(heap_copy);
		status = kVTVideoDecoderBadDataErr;
		goto failed;
	}
	if (needed > dec->annexb_cap) {
		uint8_t *grown = (uint8_t *)realloc(dec->annexb_buf, needed);
		if (grown == NULL) {
			free(heap_copy);
			status = memFullErr;
			goto failed;
		}
		dec->annexb_buf = grown;
		dec->annexb_cap = needed;
	}
	size_t annexb_len = 0;
	bool conv_ok = true;
	if (as_is) {
		if (prefix_len != 0) {
			memcpy(dec->annexb_buf, dec->param_annexb, prefix_len);
		}
		memcpy(dec->annexb_buf + prefix_len, raw_src, sample_len);
		annexb_len = needed;
	} else {
		conv_ok = iris_convert_sample_to_annexb(raw_src, sample_len, dec->nal_len_size,
		    dec->param_annexb, prefix_len, dec->annexb_buf, dec->annexb_cap, &annexb_len);
	}
	free(heap_copy);
	if (!conv_ok) {
		if (dec->errors_said++ < 8u) {
			iris_plugin_log("iris_vt[%d]: a sample of %zu bytes is not turned to Annex-B (the length prefix %u)\n", getpid(),
				sample_len, dec->nal_len_size);
		}
		status = kVTVideoDecoderBadDataErr;
		goto failed;
	}
	dec->sent_params = true;

	uint64_t tag = ++dec->next_tag;
	if (tag == 0) {
		tag = ++dec->next_tag;
	}
	if (!iris_pending_push(dec, tag, frame_ref)) {
		iris_plugin_log("iris_vt[%d]: %u frames wait for their pictures: the next is not taken\n", getpid(),
			IRIS_VT_PENDING_MAX);
		status = kVTVideoDecoderMalfunctionErr;
		goto failed;
	}

	bool emitted = false;
	status = iris_run_decode_step_Locked(dec, frame_ref, dec->annexb_buf, (uint32_t)annexb_len,
	    tag, 0, &emitted);
	if (status != noErr) {
		if (iris_pending_pop(dec, tag) != NULL) {
			goto failed;
		}
		pthread_mutex_unlock(&dec->lock);
		return status;
	}

	while (emitted) {
		emitted = false;
		if (!iris_pending_any(dec)) {
			break;
		}
		status = iris_run_decode_step_Locked(dec, NULL, NULL, 0, 0, IRIS_FRAME_POLL, &emitted);
		if (status != noErr) {
			iris_pending_abort_all(dec, status);
			break;
		}
	}

	pthread_mutex_unlock(&dec->lock);
	return status;

failed:
	/* iOS 26 waits for EmitDecodedFrame even after decode_frame returns an error. */
	if (dec->session != NULL) {
		static uint32_t failed_said;
		if (failed_said++ < 40u) {
			iris_plugin_log("iris_vt[%d]: a decode call fails with %d (the frame %p): its picture is never shown\n", getpid(),
				(int)status, frame_ref);
		}
		(void)VTDecoderSessionEmitDecodedFrame(dec->session, frame_ref, status,
		    kVTDecodeInfo_FrameDropped, NULL);
	}
	if (info_flags_out != NULL) {
		*info_flags_out |= kVTDecodeInfo_FrameDropped;
	}
	pthread_mutex_unlock(&dec->lock);
	return status;
}

/*
 * (a diagnostic, 2026-12-10: patch-vt-plugin-4.py) What each decode call is answered, when that is not noErr, and the
 * decode flags of the first calls: kVTDecodeFrame_EnableAsynchronousDecompression (1) says a frame may be answered
 * after its call returns.
 */
static OSStatus
iris_vt_decode_frame(CFTypeRef decoder, VTDecodeFrameRef frame_ref, CMSampleBufferRef sample_buf,
    VTDecodeFrameFlags decode_flags, VTDecodeInfoFlags *info_flags_out)
{
	static uint32_t said, flags_said;

	uint64_t call_begun = iris_now_ns();
	OSStatus status = iris_vt_decode_frame_inner(decoder, frame_ref, sample_buf, decode_flags, info_flags_out);
	if (said++ < 120u) {
		uint64_t call_end = iris_now_ns();
		iris_plugin_log("iris_vt[%d]: a decode call is answered %d (the frame %p, the flags %#x) at %llu.%03llu: took %lld ms\n", getpid(),
			(int)status, frame_ref, (unsigned)decode_flags, (unsigned long long)(call_end / 1000000000ull),
			(unsigned long long)((call_end / 1000000ull) % 1000ull), (long long)((call_end - call_begun) / 1000000ull));
	}
	if (flags_said++ < 3u) {
		iris_plugin_log("iris_vt[%d]: a decode call (the frame %p): the flags %#x, asynchronous %u\n", getpid(), frame_ref,
			(unsigned)decode_flags, (unsigned)((decode_flags & 1u) != 0));
	}
	return status;
}

static OSStatus
iris_vt_finish_delayed_frames_inner(CFTypeRef decoder)
{
	struct iris_vt_decoder *dec = (struct iris_vt_decoder *)CMBaseObjectGetDerivedStorage(decoder);
	if (dec == NULL) {
		return paramErr;
	}
	pthread_mutex_lock(&dec->lock);
	OSStatus status = noErr;
	if (dec->software) {
		/* (2026-12-20) AV1 by dav1d: what its threads hold is taken out, each for its frame */
		status = iris_sw_finish_Locked(dec);
		pthread_mutex_unlock(&dec->lock);
		return status;
	}
	if (dec->fd >= 0 && dec->session_id != 0 && dec->session != NULL) {
		bool drain_completed = false;
		for (uint32_t step = 0; step < IRIS_VT_PENDING_MAX; step++) {
			if (!iris_pending_any(dec)) {
				/* VT can finish repeatedly between samples without resetting the decoder. */
				if (step == 0) {
					pthread_mutex_unlock(&dec->lock);
					return noErr;
				}
				break;
			}
			bool emitted = false;
			status = iris_run_decode_step_Locked(dec, NULL, NULL, 0, 0, IRIS_FRAME_DRAIN, &emitted);
			if (status != noErr || !emitted) {
				if (status == noErr && !emitted) {
					drain_completed = true;
				}
				break;
			}
		}
		/* (the drain having come to its end, the flush would ask the firmware for another: not sent -- the K90
		 * port's finding) */
		if (!drain_completed) {
			uint32_t sid = dec->session_id;
			if (iris_sys_ioctl(dec->fd, IRIS_IOC_FLUSH_SESSION, &sid) != 0 && status == noErr)
				status = kVTVideoDecoderMalfunctionErr;
		}
		if (iris_pending_any(dec) && status == noErr) status = kVTVideoDecoderMalfunctionErr;
		iris_pending_abort_all(dec, status);
		dec->sent_params = false;
	}
	pthread_mutex_unlock(&dec->lock);
	return status;
}

/*
 * (a diagnostic, 2026-12-10: patch-vt-plugin-5.py) VideoToolbox's asks for the delayed frames: how many frames
 * waited and what was answered, the first forty.
 */
static OSStatus
iris_vt_finish_delayed_frames(CFTypeRef decoder)
{
	static uint32_t said;
	struct iris_vt_decoder *dec = (struct iris_vt_decoder *)CMBaseObjectGetDerivedStorage(decoder);
	uint32_t waiting = 0;
	for (uint32_t i = 0; dec != NULL && i < IRIS_VT_PENDING_MAX; i++) waiting += dec->pending[i].in_use != 0;
	uint64_t ask_begun = iris_now_ns();
	OSStatus status = iris_vt_finish_delayed_frames_inner(decoder);
	if (said++ < 40u) {
		uint64_t ask_end = iris_now_ns();
		iris_plugin_log("iris_vt[%d]: VideoToolbox asks for the delayed frames at %llu.%03llu: %u waited, answered %d, took %lld ms\n",
			getpid(), (unsigned long long)(ask_end / 1000000000ull), (unsigned long long)((ask_end / 1000000ull) % 1000ull),
			waiting, (int)status, (long long)((ask_end - ask_begun) / 1000000ull));
	}
	return status;
}

static const struct iris_cm_base_class g_iris_cm_base_class = {
	.version = 1,
	.derived_storage_size = sizeof(struct iris_vt_decoder),
	.initialize = NULL,
	.invalidate = iris_vt_invalidate,
	.finalize = iris_vt_finalize,
	.copy_debug_description = iris_vt_copy_debug_description,
	.copy_property = iris_vt_copy_property,
	.set_property = iris_vt_set_property,
	.equal = NULL,
	.hash = NULL,
};

static const struct iris_vt_decoder_class g_iris_vt_decoder_class = {
	.version = 2,
	.start_session = iris_vt_start_session,
	.decode_frame = iris_vt_decode_frame,
	.copy_supported_properties = iris_vt_copy_supported_properties,
	.slot_20 = NULL,
	.slot_28 = NULL,
	.can_accept_format = iris_vt_can_accept_format,
	.finish_delayed_frames = iris_vt_finish_delayed_frames,
	.reset_format = iris_vt_reset_format,
	.slot_48 = NULL,
};

static const struct iris_cm_vtable g_iris_vt_vtable = {
	.reserved = 0,
	.base_class = &g_iris_cm_base_class,
	.derived_class = &g_iris_vt_decoder_class,
};

static OSStatus
iris_decoder_create_instance(CMVideoCodecType codec_type, CFAllocatorRef allocator, CFTypeRef *out_decoder)
{
	iris_plugin_log("iris_vt[%d]: create codec=0x%08x allocator=%p out=%p\n",
	    getpid(), codec_type, allocator, (void *)out_decoder);
	if (out_decoder == NULL) {
		return paramErr;
	}
	uint32_t iris_codec = 0;
	if (codec_type == kCMVideoCodecType_H264) {
		iris_codec = IRIS_CODEC_H264;
	} else if (codec_type == kCMVideoCodecType_HEVC || codec_type == (CMVideoCodecType)'hev1') {
		iris_codec = IRIS_CODEC_HEVC;
	} else if (codec_type == (CMVideoCodecType)'vp09') {
		iris_codec = IRIS_CODEC_VP9;
	} else if (codec_type == (CMVideoCodecType)'av01') {
		iris_codec = IRIS_CODEC_AV1;
	} else {
		return kVTCouldNotFindVideoDecoderErr;
	}

	CFTypeRef obj = NULL;
	CFTypeID class_id = VTVideoDecoderGetClassID();
	iris_plugin_log("iris_vt[%d]: create class=%p vtable=%p\n",
	    getpid(), (void *)(uintptr_t)class_id, (const void *)&g_iris_vt_vtable);
	OSStatus status = CMDerivedObjectCreate(allocator, &g_iris_vt_vtable, class_id, &obj);
	iris_plugin_log("iris_vt[%d]: create result=%d object=%p\n", getpid(), (int)status, obj);
	if (status != noErr || obj == NULL) {
		return status != noErr ? status : memFullErr;
	}
	struct iris_vt_decoder *dec = (struct iris_vt_decoder *)CMBaseObjectGetDerivedStorage(obj);
	memset(dec, 0, sizeof(*dec));
	pthread_mutex_init(&dec->lock, NULL);
	dec->lock_init = true;
	dec->codec = codec_type;
	dec->iris_codec = iris_codec;
	dec->fd = -1;
	/* (2026-12-20) AV1 by dav1d (videotoolbox_iris_sw.inc), unless /hakios/etc/iris-vt-av1-hw asks for the hardware's */
#ifdef IRIS_VT_DAV1D
	dec->software = iris_sw_wanted(iris_codec);
	dec->sw_threads = IRIS_SW_THREADS;
#else
	dec->software = false;
#endif
	*out_decoder = obj;
	return noErr;
}

static void
iris_register_once(void)
{
	/* (2026-12-20) 'av01' is registered always: AV1 is decoded in software here, by dav1d (videotoolbox_iris_sw.inc), whether or not
	 * the tablet's decoder is up -- which, for AV1, it cannot be: its firmware makes no AV1 session (NOTES-AV1.md). The others as
	 * the hardware says of itself. */
	int fd = iris_sys_open("/dev/hakios-iris", O_RDWR | O_CLOEXEC);
	struct iris_device_info info;
	int rc = -1;

	memset(&info, 0, sizeof(info));
	if (fd >= 0) {
		rc = iris_sys_ioctl(fd, IRIS_IOC_GET_INFO, &info);
		(void)iris_sys_close(fd);
	}
	const bool hw_ready = rc == 0 && (info.flags & IRIS_INFO_HW_READY) != 0;
	if (!hw_ready) {
		iris_plugin_log("iris_vt: VPU not ready (rc=%d flags=0x%x); H.264 and HEVC stay with Apple's software VideoToolbox decoders\n",
		    rc, info.flags);
	}

	int32_t rating = 200;
	CFNumberRef cf_rating = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &rating);
	/* (an experiment, 2026-12-10: patch-vt-plugin-7.py) a file /hakios/etc/iris-vt-as-software has the decoders
	 * registered as not accelerated by hardware: VideoToolbox then keeps their sessions in the process that decodes,
	 * as it keeps the software decoders of Apple */
	int flag_fd = iris_sys_open("/hakios/etc/iris-vt-as-software", O_RDONLY | O_CLOEXEC);
	bool as_software = flag_fd >= 0;
	if (flag_fd >= 0) (void)iris_sys_close(flag_fd);
	const void *keys[] = { kVTVideoDecoder_IsHardwareAccelerated, kVTVideoDecoderInfo_Rating };
	const void *vals[] = { as_software ? kCFBooleanFalse : kCFBooleanTrue, cf_rating };
	CFDictionaryRef info_dict = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 2,
	    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

	OSStatus s_avc = noErr, s_hvc1 = noErr, s_hev1 = noErr, s_vp9 = noErr, s_av1 = noErr;
	if (hw_ready && (info.codecs_mask & IRIS_CODEC_MASK_H264) != 0) {
		s_avc = VTRegisterVideoDecoderWithInfo(kCMVideoCodecType_H264, info_dict, iris_decoder_create_instance);
	}
	if (hw_ready && (info.codecs_mask & IRIS_CODEC_MASK_HEVC) != 0) {
		s_hvc1 = VTRegisterVideoDecoderWithInfo(kCMVideoCodecType_HEVC, info_dict, iris_decoder_create_instance);
		s_hev1 = VTRegisterVideoDecoderWithInfo((CMVideoCodecType)'hev1', info_dict, iris_decoder_create_instance);
	}
	/* (VP9: what the kernel's IRIS_CODEC_MASK_VP9 says of the firmware) */
	if (hw_ready && (info.codecs_mask & IRIS_CODEC_MASK_VP9) != 0) {
		s_vp9 = VTRegisterVideoDecoderWithInfo((CMVideoCodecType)'vp09', info_dict, iris_decoder_create_instance);
	}
	/* ('av01': with the others it is said accelerated by hardware, that VideoToolbox keep its session in videocodecd -- where this
	 * library is given; in the process that decodes, the library would have to be given there for it) */
#ifdef IRIS_VT_DAV1D
	s_av1 = VTRegisterVideoDecoderWithInfo((CMVideoCodecType)'av01', info_dict, iris_decoder_create_instance);
#else
	if (hw_ready && (info.codecs_mask & IRIS_CODEC_MASK_AV1) != 0) {
		s_av1 = VTRegisterVideoDecoderWithInfo((CMVideoCodecType)'av01', info_dict, iris_decoder_create_instance);
	}
#endif
	if (info_dict) CFRelease(info_dict);
	if (cf_rating) CFRelease(cf_rating);
	iris_plugin_log("iris_vt[%d]: registered the tablet's decoders (avc1=%d hvc1=%d hev1=%d vp09=%d av01=%d%s)%s\n", getpid(),
	    (int)s_avc, (int)s_hvc1, (int)s_hev1, (int)s_vp9, (int)s_av1,
#ifdef IRIS_VT_DAV1D
	    (hw_ready && (info.codecs_mask & IRIS_CODEC_MASK_AV1) != 0) ? "" : ", av01 in software by dav1d unless /hakios/etc/iris-vt-av1-hw",
#endif
	    as_software ? ", as not accelerated by hardware (iris-vt-as-software)" : "");
}

void
register_iris_videotoolbox_decoders(void)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
#ifdef IRIS_VT_HOST_TEST
	(void)once;
	iris_register_once();
#else
	pthread_once(&once, iris_register_once);
#endif
}

#ifndef IRIS_VT_HOST_TEST
__attribute__((constructor))
static void
iris_plugin_init(void)
{
	register_iris_videotoolbox_decoders();
}
#endif
