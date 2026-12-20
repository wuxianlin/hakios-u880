/*
 * The VideoToolbox encoder of the tablet's video encoder (2026-12-13, the Alldocube U880): the encoder class of VideoToolbox's
 * plug-ins, as Apple's AppleVideoEncoder.bundle implements it for its own hardware encoder -- the nine calls of a session
 * (the start, a frame's encoding, the completing of the frames, the properties, the preparing, and the three of a multi-pass
 * session), each at the place VideoToolbox expects it, and a frame handed back with VTEncoderSessionEmitEncodedFrame -- on the
 * kernel's encoder (drivers/board/iris_enc.inc through /dev/hakios-iris: the VPU's own engines, H.264 and HEVC).
 *
 * A recording needs it. VideoToolbox has here no H.264 encoder and no hardware one (the iPhone's are not for this SoC), and
 * the only HEVC one (VCPHEVC: the HEIC photograph's, a picture at a time) made the Camera application's movie at an
 * IOSurface a frame, with no movie written (runs 552 to 560). A compression session takes a hardware encoder by default
 * (VideoToolbox's kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder is true unless said otherwise), and the Camera
 * application's movies are HEVC ('hvc1', run 560): so this is registered for 'hvc1' and for 'avc1', accelerated by
 * hardware. A picture bigger than the kernel's encoder keeps buffers for -- a photograph's -- is Apple's software HEVC (VCPHEVC)
 * again: its encoder object, made in the encoder by the factory it is registered with, and stood for by it (below, the way of a session).
 *
 * The stream: Annex B from the firmware. The parameter sets (SPS and PPS; for HEVC VPS too) are taken out of the first frame
 * that carries them into the format description's 'avcC' ('hvcC'); every other NAL unit is given a length of four bytes: what
 * 'avc1' ('hvc1') samples are made of. One frame is encoded in its call (the kernel's encoder is synchronous: a picture in, a
 * frame out) and handed back in the same call.
 *
 * What is said of the encoder at the registration is what Apple's own plug-in says of its (run 574: the registration's first
 * making gave VideoToolbox the place of its key -- what dlsym returns for an exported word -- for the key itself, and
 * CoreFoundation, hashing it for the dictionary, read a pointer for an object: the camera daemon crashed at each of its starts).
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "iris_ioctl.h"            /* the kernel's drivers/board/iris_ioctl.h: the ioctl set */

#ifndef paramErr
#define paramErr                        ((OSStatus)-50)
#endif
#ifndef memFullErr
#define memFullErr                      ((OSStatus)-108)
#endif
#define ENC_FRAME_BYTES             (4u * 1024u * 1024u)   /* the most one frame may hold (a key frame of noise: 1.07 MB) */
#define ENC_SAY_EVERY                30u                   /* a line for the thirtieth frame, and the first three */
/* the SDK's headers do not name it: the system has it */
extern int pthread_set_qos_class_self_np(qos_class_t, int);
/* the words of VideoToolbox for what an encoder is (VTVideoEncoderList.h has the ones of its lists) */
extern const CFStringRef kVTVideoEncoder_IsHardwareAccelerated;

extern int hakios_capture_log_fd(void);       /* (inject_capture.c: the console, kept aside from fd 2) */
static bool g_enc_registered;

static void
enc_say(const char *format, ...) __attribute__((format(printf, 1, 2)));

static void
enc_say(const char *format, ...)
{
	char line[400];
	va_list ap;
	int n = snprintf(line, sizeof(line), "hakios: enc: ");

	va_start(ap, format);
	n += vsnprintf(line + n, sizeof(line) - (size_t)n, format, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 2) {
		n = (int)sizeof(line) - 2;
	}
	line[n++] = '\n';
	write(hakios_capture_log_fd(), line, (size_t)n);
}

/* one description of a value for the log, on one line */
static void
enc_text(CFTypeRef value, char *text, size_t room)
{
	text[0] = '\0';
	if (value != NULL) {
		CFStringRef d = CFCopyDescription(value);

		if (d != NULL) {
			CFStringGetCString(d, text, (CFIndex)room, kCFStringEncodingUTF8);
			CFRelease(d);
		}
	}
	for (char *c = text; *c; c++) {
		*c = *c == '\n' || *c == '\t' ? ' ' : *c;
	}
	for (char *c; (c = strstr(text, "  ")) != NULL;) {
		memmove(c + 1, c + 2, strlen(c + 2) + 1);
	}
}

/* ---- VideoToolbox's encoder class, as its own plug-in implements it ------------------------------------- */

typedef struct OpaqueVTEncoderSession *VTEncoderSessionRef;

extern CFTypeID VTVideoEncoderGetClassID(void);
extern OSStatus CMDerivedObjectCreate(CFAllocatorRef allocator, const void *vtable, CFTypeID classID, CFTypeRef *outObject);
extern void *CMBaseObjectGetDerivedStorage(CFTypeRef obj);
extern OSStatus VTRegisterVideoEncoderWithInfo(CMVideoCodecType codecType, CFDictionaryRef encoderInfo,
    OSStatus (*createInstance)(CMVideoCodecType codecType, CFAllocatorRef allocator, CFTypeRef *outEncoder));
extern OSStatus VTEncoderSessionSetPixelBufferAttributes(VTEncoderSessionRef session, CFDictionaryRef attributes);
extern OSStatus VTEncoderSessionEmitEncodedFrame(VTEncoderSessionRef session, void *frameRef, OSStatus status,
    VTEncodeInfoFlags infoFlags, CMSampleBufferRef sampleBuffer);

struct enc_base_class {
	uint64_t        version;                /* 1 */
	uint64_t        storage_size;
	OSStatus        (*initialize)(CFTypeRef encoder);
	OSStatus        (*invalidate)(CFTypeRef encoder);
	void            (*finalize)(CFTypeRef encoder);
	CFStringRef     (*copy_debug_description)(CFTypeRef encoder);
	OSStatus        (*copy_property)(CFTypeRef encoder, CFStringRef key, CFAllocatorRef allocator, void *out_val);
	OSStatus        (*set_property)(CFTypeRef encoder, CFStringRef key, CFTypeRef val);
	Boolean         (*equal)(CFTypeRef a, CFTypeRef b);
	CFHashCode      (*hash)(CFTypeRef encoder);
};

/*
 * The derived class. Apple's H.264 encoder's says version 3 and fills the places of tiles after seven empty ones (+0x88 to
 * +0xa0; HEVC's, version 4, one more): none is made here, and the places are kept, that VideoToolbox finds them empty where
 * it looks.
 */
struct enc_class {
	uint64_t        version;                /* 3: Apple's H.264 encoder's */
	OSStatus        (*start_session)(CFTypeRef encoder, VTEncoderSessionRef session, CMVideoDimensions dimensions,
	    CFAllocatorRef allocator);
	OSStatus        (*encode_frame)(CFTypeRef encoder, void *frame_ref, CVImageBufferRef image_buffer,
	    CMTime presentation_time_stamp, CMTime duration, CFDictionaryRef frame_properties, void *info_flags_out);
	OSStatus        (*complete_frames)(CFTypeRef encoder, void *complete_until);
	OSStatus        (*copy_supported_property_dictionary)(CFTypeRef encoder, CFDictionaryRef *out);
	OSStatus        (*set_properties)(CFTypeRef encoder, CFDictionaryRef property_dictionary);
	void *          slot_30;
	OSStatus        (*prepare_to_encode_frames)(CFTypeRef encoder);
	OSStatus        (*begin_pass)(CFTypeRef encoder, uint32_t begin_pass_flags, void *x2);
	OSStatus        (*end_pass)(CFTypeRef encoder, Boolean *further_passes_requested_out, void *x2);
	void *          slot_50, *slot_58, *slot_60, *slot_68, *slot_70, *slot_78, *slot_80;
	void *          start_tile_session, *prepare_to_encode_tiles, *encode_tile, *complete_tiles;
};

struct enc_vtable {
	const void *                 reserved;
	const struct enc_base_class *base;
	const struct enc_class      *derived;
};

struct iris_vt_encoder {
	pthread_mutex_t lock;
	bool            lock_init;
	int             fd;
	uint32_t        sid;                    /* the kernel's session, 0 until open */
	bool            opened_kernel;
	CFTypeRef                     inner;          /* the software codec's encoder this one stands for (NULL: the kernel's) */
	const struct enc_vtable      *inner_vtable;
	VTEncoderSessionRef session;
	int32_t         width, height;
	uint32_t        codec;                  /* IRIS_CODEC_H264, IRIS_CODEC_HEVC */
	uint32_t        bitrate;                /* bits a second */
	uint32_t        fps;                    /* frames a second, as expected */
	double          gop_seconds;            /* between key frames */
	bool            realtime;
	/* the firmware's frame, and the sample made of it */
	uint8_t         *frame;
	size_t          frame_cap;
	uint8_t         *sample;
	size_t          sample_cap;
	/* the parameter sets, out of the stream's first frames */
	uint8_t         sps[512], pps[128], vps[512];
	size_t          sps_len, pps_len, vps_len;
	CMVideoFormatDescriptionRef format;
	uint64_t        frames_in, frames_out, bytes_out;
	uint32_t        properties_said;        /* how many of the property settings were said (the first forty) */
};

static OSStatus enc_open_kernel(struct iris_vt_encoder *enc);
static void enc_close_kernel(struct iris_vt_encoder *enc);

/* Apple's pointers of code and of classes are signed: their upper sixteen bits are the signature's place, an address the rest */
#define ENC_ADDRESS(p)        ((void *)((uintptr_t)(p) & 0x0000ffffffffffffULL))

typedef OSStatus (*enc_slot_start_t)(CFTypeRef, VTEncoderSessionRef, CMVideoDimensions, CFAllocatorRef);
typedef OSStatus (*enc_slot_frame_t)(CFTypeRef, void *, CVImageBufferRef, CMTime, CMTime, CFDictionaryRef, void *);
typedef OSStatus (*enc_slot_complete_t)(CFTypeRef, void *);
typedef OSStatus (*enc_slot_supported_t)(CFTypeRef, CFDictionaryRef *);
typedef OSStatus (*enc_slot_prepare_t)(CFTypeRef);
typedef OSStatus (*enc_base_invalidate_t)(CFTypeRef);
typedef OSStatus (*enc_base_copy_property_t)(CFTypeRef, CFStringRef, CFAllocatorRef, void *);
typedef OSStatus (*enc_base_set_property_t)(CFTypeRef, CFStringRef, CFTypeRef);

#define ENC_CALL(type, function, ...)    (((type)ENC_ADDRESS(function))(__VA_ARGS__))

/* ---- the properties ------------------------------------------------------------------------------------ */

static bool
number_of(CFTypeRef value, double *out)
{
	return value != NULL && CFGetTypeID(value) == CFNumberGetTypeID() &&
	    CFNumberGetValue((CFNumberRef)value, kCFNumberDoubleType, out);
}

static void
property_said(struct iris_vt_encoder *enc, const char *how, CFTypeRef key, CFTypeRef value)
{
	char k[100] = "", text[200] = "";

	if (enc->properties_said >= 40u) {
		return;
	}
	enc->properties_said++;
	if (key != NULL && CFGetTypeID(key) == CFStringGetTypeID()) {
		CFStringGetCString((CFStringRef)key, k, sizeof(k), kCFStringEncodingUTF8);
	}
	enc_text(value, text, sizeof(text));
	enc_say("%s %s%s%s", how, k, value != NULL ? " = " : "", text);
}

static OSStatus
enc_set_property(struct iris_vt_encoder *enc, CFStringRef key, CFTypeRef val)
{
	double n;

	if (key == NULL || val == NULL) {
		return paramErr;
	}
	property_said(enc, "set", key, val);
	if (enc->inner != NULL) {
		return ENC_CALL(enc_base_set_property_t, enc->inner_vtable->base->set_property, enc->inner, key, val);
	}
	if (CFEqual(key, CFSTR("AverageBitRate")) && number_of(val, &n)) {
		if (n >= 100000.0 && n <= 200000000.0) {
			enc->bitrate = (uint32_t)n;
		}
	} else if (CFEqual(key, CFSTR("ExpectedFrameRate")) && number_of(val, &n)) {
		if (n >= 1.0 && n <= 240.0) {
			enc->fps = (uint32_t)(n + 0.5);
		}
	} else if (CFEqual(key, CFSTR("MaxKeyFrameIntervalDuration")) && number_of(val, &n)) {
		if (n > 0.0) {
			enc->gop_seconds = n;
		}
	} else if (CFEqual(key, CFSTR("MaxKeyFrameInterval")) && number_of(val, &n)) {
		if (n >= 1.0) {
			enc->gop_seconds = n / (double)(enc->fps != 0 ? enc->fps : 30u);
		}
	} else if (CFEqual(key, CFSTR("RealTime"))) {
		enc->realtime = CFEqual(val, kCFBooleanTrue);
	} else if (CFEqual(key, CFSTR("ProfileLevel")) || CFEqual(key, CFSTR("DataRateLimits")) ||
	    CFEqual(key, CFSTR("ConstantBitRate")) || CFEqual(key, CFSTR("Quality")) ||
	    CFEqual(key, CFSTR("AllowFrameReordering")) || CFEqual(key, CFSTR("AllowTemporalCompression")) ||
	    CFEqual(key, CFSTR("MaxFrameDelayCount")) || CFEqual(key, CFSTR("PrioritizeEncodingSpeedOverQuality")) ||
	    CFEqual(key, CFSTR("UsingHardwareAcceleratedVideoEncoder")) || CFEqual(key, CFSTR("MaximizePowerEfficiency")) ||
	    CFEqual(key, CFSTR("ThreadCount")) || CFEqual(key, CFSTR("AspectRatioFrameDurationPolicy")) ||
	    CFEqual(key, CFSTR("SourceFrameCount")) || CFEqual(key, CFSTR("ColorPrimaries")) ||
	    CFEqual(key, CFSTR("TransferFunction")) || CFEqual(key, CFSTR("YCbCrMatrix")) ||
	    CFEqual(key, CFSTR("FullRangeVideo")) || CFEqual(key, CFSTR("PixelAspectRatio")) ||
	    CFEqual(key, CFSTR("CleanAperture")) || CFEqual(key, CFSTR("FieldCount")) ||
	    CFEqual(key, CFSTR("InputPixelFormat")) || CFEqual(key, CFSTR("NumberOfSlices")) ||
	    CFEqual(key, CFSTR("BaseLayerBitRate"))) {
		/* taken as said: none of them is the kernel's to change (the stream is progressive, in display order) */
	} else {
		return kVTPropertyNotSupportedErr;
	}
	return noErr;
}

static OSStatus
enc_copy_property(struct iris_vt_encoder *enc, CFStringRef key, void *out_val)
{
	double n;
	CFNumberRef number;
	CFTypeRef *out = (CFTypeRef *)out_val;

	if (key == NULL || out == NULL) {
		return paramErr;
	}
	*out = NULL;
	if (enc->inner != NULL) {
		return ENC_CALL(enc_base_copy_property_t, enc->inner_vtable->base->copy_property, enc->inner, key, kCFAllocatorDefault, out_val);
	}
	if (CFEqual(key, CFSTR("UsingHardwareAcceleratedVideoEncoder")) || CFEqual(key, CFSTR("IsHardwareAccelerated"))) {
		*out = CFRetain(kCFBooleanTrue);
	} else if (CFEqual(key, CFSTR("AllowFrameReordering")) || CFEqual(key, CFSTR("AllowTemporalCompression"))) {
		*out = CFRetain(CFEqual(key, CFSTR("AllowFrameReordering")) ? kCFBooleanFalse : kCFBooleanTrue);
	} else if (CFEqual(key, CFSTR("RealTime"))) {
		*out = CFRetain(enc->realtime ? kCFBooleanTrue : kCFBooleanFalse);
	} else if (CFEqual(key, CFSTR("AverageBitRate")) || CFEqual(key, CFSTR("ExpectedFrameRate")) ||
	    CFEqual(key, CFSTR("MaxKeyFrameInterval")) || CFEqual(key, CFSTR("MaxKeyFrameIntervalDuration"))) {
		if (CFEqual(key, CFSTR("AverageBitRate"))) {
			n = (double)enc->bitrate;
		} else if (CFEqual(key, CFSTR("ExpectedFrameRate"))) {
			n = (double)enc->fps;
		} else if (CFEqual(key, CFSTR("MaxKeyFrameInterval"))) {
			n = floor(enc->gop_seconds * (double)(enc->fps != 0 ? enc->fps : 30u) + 0.5);
		} else {
			n = enc->gop_seconds;
		}
		number = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &n);
		if (number == NULL) {
			return memFullErr;
		}
		*out = number;
	} else if (CFEqual(key, CFSTR("ProfileLevel"))) {
		*out = CFRetain(enc->codec == IRIS_CODEC_HEVC ? kVTProfileLevel_HEVC_Main_AutoLevel :
		    kVTProfileLevel_H264_High_AutoLevel);
	} else {
		return kVTPropertyNotSupportedErr;
	}
	return noErr;
}

#define ENC_SUPPORTED_KEYS          22u
static const void *const enc_supported_keys[ENC_SUPPORTED_KEYS] = {
	CFSTR("ProfileLevel"), CFSTR("AverageBitRate"), CFSTR("DataRateLimits"), CFSTR("RealTime"), CFSTR("ExpectedFrameRate"),
	CFSTR("MaxKeyFrameInterval"), CFSTR("MaxKeyFrameIntervalDuration"), CFSTR("MaxFrameDelayCount"),
	CFSTR("AllowFrameReordering"), CFSTR("AllowTemporalCompression"), CFSTR("PrioritizeEncodingSpeedOverQuality"),
	CFSTR("UsingHardwareAcceleratedVideoEncoder"), CFSTR("InputPixelFormat"), CFSTR("ConstantBitRate"),
	CFSTR("NumberOfSlices"), CFSTR("ColorPrimaries"), CFSTR("TransferFunction"), CFSTR("YCbCrMatrix"),
	CFSTR("FullRangeVideo"), CFSTR("PixelAspectRatio"), CFSTR("Quality"), CFSTR("SourceFrameCount"),
};

static OSStatus
enc_supported_properties(CFDictionaryRef *out)
{
	const void *values[ENC_SUPPORTED_KEYS];
	CFDictionaryRef empty = CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0,
	    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);

	if (out == NULL) {
		return paramErr;
	}
	*out = NULL;
	if (empty == NULL) {
		return memFullErr;
	}
	for (size_t i = 0; i < ENC_SUPPORTED_KEYS; i++) {
		values[i] = empty;
	}
	*out = CFDictionaryCreate(kCFAllocatorDefault, enc_supported_keys, values, (CFIndex)ENC_SUPPORTED_KEYS,
	    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFRelease(empty);
	return *out != NULL ? noErr : memFullErr;
}

/* ---- the kernel's session ------------------------------------------------------------------------------ */

static OSStatus
enc_open_kernel(struct iris_vt_encoder *enc)
{
	struct iris_enc_params p;
	int error, why;

	if (enc->opened_kernel) {
		return noErr;
	}
	if (enc->fd < 0 || enc->width < 64 || enc->height < 64) {
		enc_say("no encoder: %s\n", enc->fd < 0 ? "no /dev/hakios-iris" : "the session has no size yet");
		return kVTVideoEncoderNotAvailableNowErr;
	}
	if (enc->frame == NULL) {
		enc->frame = malloc(ENC_FRAME_BYTES);
		enc->sample = malloc(ENC_FRAME_BYTES + 65536u);
		if (enc->frame == NULL || enc->sample == NULL) {
			return memFullErr;
		}
		enc->frame_cap = ENC_FRAME_BYTES;
		enc->sample_cap = ENC_FRAME_BYTES + 65536u;
	}
	memset(&p, 0, sizeof(p));
	p.codec_type = enc->codec;
	p.width = (uint32_t)enc->width;
	p.height = (uint32_t)enc->height;
	p.frame_rate = enc->fps;
	p.bitrate = enc->bitrate;
	p.gop = enc->fps != 0 ? (uint32_t)(enc->gop_seconds * (double)enc->fps + 0.5) : 0u;
	if (p.gop != 0u) {
		p.gop -= 1u;                /* the firmware's: an IDR every GOP + 1 pictures */
	}
	error = ioctl(enc->fd, IRIS_IOC_ENC_OPEN, &p);
	why = errno;
	if (error != 0) {
		enc_say("the kernel's session %dx%d not opened (%s)%s\n", enc->width, enc->height, strerror(why),
		    why == EBUSY ? ": four are open" : "");
		return why == EBUSY ? kVTVideoEncoderNotAvailableNowErr : kVTVideoEncoderMalfunctionErr;
	}
	enc->sid = p.session_id;
	enc->opened_kernel = true;
	enc_say("the kernel's session %u: %s %dx%d, %u frames a second, %u bit/s, a key frame every %.2f s\n", enc->sid,
	    enc->codec == IRIS_CODEC_HEVC ? "HEVC" : "H.264", enc->width, enc->height, enc->fps, enc->bitrate, enc->gop_seconds);
	return noErr;
}

static void
enc_close_kernel(struct iris_vt_encoder *enc)
{
	uint32_t sid = enc->sid;

	if (sid == 0) {
		return;
	}
	enc->sid = 0;
	enc->opened_kernel = false;
	if (ioctl(enc->fd, IRIS_IOC_CLOSE_SESSION, &sid) != 0) {
		enc_say("the kernel's session %u not closed (%s)\n", sid, strerror(errno));
	} else {
		enc_say("the kernel's session %u closed: %llu pictures, %llu frames, %llu bytes\n", sid,
		    (unsigned long long)enc->frames_in, (unsigned long long)enc->frames_out,
		    (unsigned long long)enc->bytes_out);
	}
}

/* ---- the stream ---------------------------------------------------------------------------------------- */

/* the NAL unit's type: the first byte's low five bits (H.264), or of the first byte and the second's (HEVC) */
static uint8_t
nal_type(const uint8_t *nal, bool hevc)
{
	return hevc ? (uint8_t)((nal[0] >> 1) & 0x3f) : (uint8_t)(nal[0] & 0x1f);
}

static void
keep_set(uint8_t *to, size_t *to_len, size_t room, const uint8_t *from, size_t len)
{
	if (len != 0 && len <= room) {
		memcpy(to, from, len);
		*to_len = len;
	}
}

/*
 * A frame of Annex B made a sample of: every NAL unit but the parameter sets is given a length of four bytes; the parameter
 * sets are kept for the format description. Returns the sample's bytes (0: none); `key` says whether the frame begins a
 * stream (an IDR, an I, a CRA or a BLA picture in it).
 */
static size_t
make_sample(struct iris_vt_encoder *enc, const uint8_t *p, size_t n, bool *key)
{
	const bool hevc = enc->codec == IRIS_CODEC_HEVC;
	size_t written = 0, i = 0;

	*key = false;
	while (i + 3 <= n) {
		size_t code = 0;

		if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
			code = 3;
		} else if (i + 4 <= n && p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 0 && p[i + 3] == 1) {
			code = 4;
		}
		if (code == 0) {
			i++;
			continue;
		}
		size_t start = i + code, end = n;

		for (size_t j = start; j + 3 <= n; j++) {
			if (p[j] == 0 && p[j + 1] == 0 && (p[j + 2] == 1 || (p[j + 2] == 0 && j + 4 <= n && p[j + 3] == 1))) {
				end = j;
				break;
			}
		}
		size_t len = end - start;

		while (len > 1 && p[start + len - 1] == 0) {
			len--;                  /* the zero bytes after a NAL unit (cabac_zero_words) */
		}
		if (len != 0) {
			uint8_t type = nal_type(p + start, hevc);

			if (hevc && type == 32) {
				keep_set(enc->vps, &enc->vps_len, sizeof(enc->vps), p + start, len);
			} else if (type == (hevc ? 33 : 7)) {
				keep_set(enc->sps, &enc->sps_len, sizeof(enc->sps), p + start, len);
			} else if (type == (hevc ? 34 : 8)) {
				keep_set(enc->pps, &enc->pps_len, sizeof(enc->pps), p + start, len);
			} else {
				if (hevc ? (type >= 16 && type <= 23) : (type == 5 || type == 2)) {
					*key = true;   /* a BLA, a CRA or an IDR (HEVC); an IDR or an I (H.264) */
				}
				if (written + 4 + len <= enc->sample_cap) {
					enc->sample[written] = (uint8_t)(len >> 24);
					enc->sample[written + 1] = (uint8_t)(len >> 16);
					enc->sample[written + 2] = (uint8_t)(len >> 8);
					enc->sample[written + 3] = (uint8_t)len;
					memcpy(enc->sample + written + 4, p + start, len);
					written += 4 + len;
				}
			}
		}
		i = end;
	}
	return written;
}

/* 'avcC' (the sample description's atom of H.264), or 'hvcC' (HEVC's): the parameter sets and what says them */
static CFDataRef
make_codec_config(struct iris_vt_encoder *enc)
{
	const uint8_t *sps = enc->sps, *pps = enc->pps;
	size_t sn = enc->sps_len, pn = enc->pps_len;
	uint8_t c[1536];
	size_t n = 0;

	if (sn == 0 || pn == 0) {
		return NULL;
	}
	if (enc->codec == IRIS_CODEC_HEVC) {
		if (enc->vps_len < 14 || enc->vps_len + sn + pn + 64 > sizeof(c)) {
			return NULL;
		}
		const uint8_t *vps = enc->vps;           /* the general profile, its compatibility, the level: as ITU-T H.265 lays them out */
		const uint8_t *sets[3] = { enc->vps, enc->sps, enc->pps };
		size_t lens[3] = { enc->vps_len, sn, pn };
		static const uint8_t types[3] = { 32, 33, 34 };

		c[n++] = 1;                                   /* configurationVersion */
		/* the general profile_tier_level, twelve bytes as the VPS has them after its two bytes of NAL header: the profile's
		 * space, tier and id, the compatibility flags, the constraint flags, the level (ITU-T H.265, 7.3.3) */
		memcpy(c + n, vps + 2, 12);
		n += 12;
		c[n++] = 0xf0;                            /* min_spatial_segmentation_idc: 0 */
		c[n++] = 0;
		c[n++] = 0xfc;                            /* parallelismType: 0 */
		c[n++] = 0xfd;                            /* chromaFormat: 1 (4:2:0) */
		c[n++] = 0xf8;                            /* bitDepthLumaMinus8: 0 */
		c[n++] = 0xf8;                            /* bitDepthChromaMinus8: 0 */
		c[n++] = 0;                               /* avgFrameRate */
		c[n++] = 0;
		c[n++] = 0x0f;                            /* constantFrameRate 0, numTemporalLayers 1, temporalIdNested 0, lengthSizeMinusOne 3 */
		c[n++] = 3;                               /* numOfArrays */
		for (unsigned k = 0; k < 3; k++) {
			c[n++] = (uint8_t)(0x80 | types[k]); /* array_completeness, NAL_unit_type */
			c[n++] = 0;
			c[n++] = 1;                           /* numNalus */
			c[n++] = (uint8_t)(lens[k] >> 8);
			c[n++] = (uint8_t)lens[k];
			memcpy(c + n, sets[k], lens[k]);
			n += lens[k];
		}
	} else {
		if (sn < 4 || sn + pn + 16 > sizeof(c)) {
			return NULL;
		}
		c[n++] = 1;                               /* configurationVersion */
		c[n++] = sps[1];                          /* AVCProfileIndication */
		c[n++] = sps[2];                          /* profile_compatibility */
		c[n++] = sps[3];                          /* AVCLevelIndication */
		c[n++] = 0xff;                            /* reserved, lengthSizeMinusOne: 3 */
		c[n++] = 0xe1;                            /* reserved, numOfSequenceParameterSets: 1 */
		c[n++] = (uint8_t)(sn >> 8);
		c[n++] = (uint8_t)sn;
		memcpy(c + n, sps, sn);
		n += sn;
		c[n++] = 1;                               /* numOfPictureParameterSets */
		c[n++] = (uint8_t)(pn >> 8);
		c[n++] = (uint8_t)pn;
		memcpy(c + n, pps, pn);
		n += pn;
	}
	return CFDataCreate(kCFAllocatorDefault, c, (CFIndex)n);
}

/* the format description, made once the parameter sets are in */
static OSStatus
make_format(struct iris_vt_encoder *enc)
{
	CFDataRef config;
	CMVideoDimensions dims = { enc->width, enc->height };
	CMVideoFormatDescriptionRef format = NULL;
	CFDictionaryRef atoms, extensions;
	const void *atom_key = enc->codec == IRIS_CODEC_HEVC ? CFSTR("hvcC") : CFSTR("avcC");
	const void *atom_values[] = { NULL };
	const void *keys[] = { kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms };
	const void *values[] = { NULL };
	OSStatus status;

	if (enc->format != NULL) {
		return noErr;
	}
	config = make_codec_config(enc);
	if (config == NULL) {
		return kVTVideoEncoderMalfunctionErr;
	}
	atom_values[0] = config;
	atoms = CFDictionaryCreate(kCFAllocatorDefault, &atom_key, atom_values, 1, &kCFTypeDictionaryKeyCallBacks,
	    &kCFTypeDictionaryValueCallBacks);
	values[0] = atoms;
	extensions = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
	    &kCFTypeDictionaryValueCallBacks);
	status = CMVideoFormatDescriptionCreate(kCFAllocatorDefault, enc->codec == IRIS_CODEC_HEVC ? kCMVideoCodecType_HEVC :
	    kCMVideoCodecType_H264, dims.width, dims.height, extensions, &format);
	if (extensions != NULL) {
		CFRelease(extensions);
	}
	if (atoms != NULL) {
		CFRelease(atoms);
	}
	CFRelease(config);
	if (status == noErr) {
		enc->format = format;
		enc_say("the format description: %s %dx%d, SPS %zu bytes, PPS %zu, VPS %zu\n",
		    enc->codec == IRIS_CODEC_HEVC ? "HEVC" : "H.264", dims.width, dims.height, enc->sps_len, enc->pps_len,
		    enc->vps_len);
	} else {
		enc_say("the format description not made (%d)\n", (int)status);
	}
	return status;
}

/* the sample buffer of a frame the firmware encoded (enc->sample holds its bytes) */
static OSStatus
make_sample_buffer(struct iris_vt_encoder *enc, size_t bytes, bool key, CMTime duration, CMTime pts, CMSampleBufferRef *out)
{
	CMSampleTimingInfo timing = { duration, pts };
	CMBlockBufferRef block = NULL;
	CMSampleBufferRef sample = NULL;
	size_t size = bytes;
	OSStatus status;

	*out = NULL;
	/* (run 576: the block was made with no memory for its bytes -- a block of length 0 and a data length of the frame's,
	 * kCMBlockBufferBadLengthParameterErr -- and no frame of the first movie was given: the room is asked for, assured at once,
	 * as the filling of it needs) */
	status = CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, NULL, bytes, kCFAllocatorDefault, NULL, 0, bytes,
	    kCMBlockBufferAssureMemoryNowFlag, &block);
	if (status != noErr) {
		enc_say("the sample buffer not made: the block of %zu bytes not made (%d)\n", bytes, (int)status);
		return status;
	}
	status = CMBlockBufferReplaceDataBytes(enc->sample, block, 0, bytes);
	if (status == noErr) {
		status = CMSampleBufferCreate(kCFAllocatorDefault, block, true, NULL, NULL, enc->format, 1, 1, &timing, 1, &size,
		    &sample);
	}
	CFRelease(block);
	if (status != noErr) {
		enc_say("the sample buffer not made: the block filled and the sample made of it answer %d)\n", (int)status);
		enc_say("the sample buffer not made (%d)\n", (int)status);
		return status;
	}
	CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sample, true);

	if (attachments != NULL && CFArrayGetCount(attachments) > 0) {
		CFMutableDictionaryRef a = (CFMutableDictionaryRef)CFArrayGetValueAtIndex(attachments, 0);

		CFDictionarySetValue(a, kCMSampleAttachmentKey_NotSync, key ? kCFBooleanFalse : kCFBooleanTrue);
		CFDictionarySetValue(a, kCMSampleAttachmentKey_DependsOnOthers, key ? kCFBooleanFalse : kCFBooleanTrue);
		CFDictionarySetValue(a, kCMSampleAttachmentKey_IsDependedOnByOthers, kCFBooleanTrue);
	}
	*out = sample;
	return noErr;
}

/* a frame that came back: made a sample, and given to VideoToolbox with its token */
static void
emit_frame(struct iris_vt_encoder *enc, void *frame_ref, uint32_t bytes, CMTime duration, CMTime pts)
{
	CMSampleBufferRef sample = NULL;
	bool key = false;
	size_t n = make_sample(enc, enc->frame, bytes != 0 && bytes <= enc->frame_cap ? bytes : 0u, &key);
	OSStatus status = n != 0 ? make_format(enc) : kVTVideoEncoderMalfunctionErr;

	if (status == noErr) {
		status = make_sample_buffer(enc, n, key, duration, pts, &sample);
	}
	if (status == noErr) {
		VTEncoderSessionEmitEncodedFrame(enc->session, frame_ref, noErr, 0, sample);
		enc->frames_out++;
		enc->bytes_out += bytes;
		CFRelease(sample);
		if (enc->frames_out <= 3u || enc->frames_out % ENC_SAY_EVERY == 0u) {
			enc_say("frame %llu: %u bytes%s, the sample %zu bytes, PTS %.3f s\n", (unsigned long long)enc->frames_out,
			    bytes, key ? ", a key frame" : "", n, pts.timescale != 0 ? (double)pts.value / (double)pts.timescale : 0.0);
		}
	} else {
		VTEncoderSessionEmitEncodedFrame(enc->session, frame_ref, status, kVTEncodeInfo_FrameDropped, NULL);
		enc_say("frame %llu not given (%d)\n", (unsigned long long)enc->frames_out, (int)status);
	}
}

/* ---- the class of the thread for the kernel's wait ------------------------------------------------------ */

/*
 * (run 573) The kernel's encoder waits for the firmware in short sleeps, and from the time a run's camera changes its sensor a
 * thread of no class asked -- as most threads are -- waits tens of milliseconds by turns to be woken or to get a core, where
 * one of the user-initiated class does not (the same thirty 720p pictures: 16.9 ms a picture against 4.5). The thread
 * VideoToolbox calls the encoder on is not the plug-in's to keep: its class is raised for the kernel's call and put back after
 * it (a thread of no class asked is told so again; if the system does not take that, the thread stays of the class asked).
 */
struct enc_thread_class {
	bool        raised;
	qos_class_t was;
};

static void
enc_class_raise(struct enc_thread_class *c)
{
	c->raised = false;
	c->was = qos_class_self();
	if (c->was >= QOS_CLASS_USER_INITIATED) {
		return;                             /* (0 none asked, 9 background, 17 utility, 25 user-initiated, 33 interactive) */
	}
	c->raised = pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0) == 0;
}

static void
enc_class_put_back(const struct enc_thread_class *c)
{
	static bool said;

	if (c->raised && pthread_set_qos_class_self_np(c->was, 0) != 0 && !said) {
		said = true;
		enc_say("the calling thread stays of the user-initiated class: its own (%u) is not taken back\n", (unsigned)c->was);
	}
}

/* one call of the kernel: a picture in, a frame out */
static OSStatus
encode_picture(struct iris_vt_encoder *enc, void *frame_ref, uint64_t y, uint64_t uv, uint32_t stride, uint32_t stride_uv,
    CMTime pts, CMTime duration, bool force_key)
{
	struct iris_encode_frame f;
	int error, why;

	memset(&f, 0, sizeof(f));
	f.session_id = enc->sid;
	f.in_tag = enc->frames_in + 1;
	f.in_time_us = pts.timescale != 0 && pts.value >= 0 ? (uint64_t)((double)pts.value * 1e6 / (double)pts.timescale) : 0;
	f.in_user_y = y;
	f.in_user_uv = uv;
	f.in_stride = stride;
	f.in_stride_uv = stride_uv;
	f.out_user_addr = (uint64_t)(uintptr_t)enc->frame;
	f.out_room = (uint32_t)enc->frame_cap;
	if (force_key) {
		f.flags |= IRIS_ENC_KEY_FRAME;
	}
	struct enc_thread_class cls;

	enc_class_raise(&cls);
	error = ioctl(enc->fd, IRIS_IOC_ENCODE_FRAME, &f);
	why = errno;
	enc_class_put_back(&cls);
	enc->frames_in++;
	if (error != 0) {
		enc_say("the kernel did not encode picture %llu (%s)\n", (unsigned long long)enc->frames_in, strerror(why));
		return why == ETIMEDOUT ? kVTVideoEncoderNotAvailableNowErr : kVTVideoEncoderMalfunctionErr;
	}
	if (f.out_bytes == 0 || (f.flags & IRIS_ENC_OVERFLOW) != 0) {
		enc_say("picture %llu: no frame%s\n", (unsigned long long)enc->frames_in,
		    (f.flags & IRIS_ENC_OVERFLOW) != 0 ? " that fit the room" : "");
		VTEncoderSessionEmitEncodedFrame(enc->session, frame_ref, kVTVideoEncoderMalfunctionErr, kVTEncodeInfo_FrameDropped,
		    NULL);
		return noErr;
	}
	emit_frame(enc, frame_ref, f.out_bytes, duration, pts);
	return noErr;
}

/* ---- where a session is encoded: the kernel's encoder, or the software codec's encoder this one stands for ---------- */

/*
 * (run 576) A compression session takes a hardware encoder by default, and the photograph's session is 'hvc1' as the movie's is:
 * it comes here too. The kernel's encoder keeps buffers for a picture of about three million pixels (a movie's: 1920 x 1440 at
 * the most); a photograph's (4032 x 3024, 2016 x 1512) is more than its place holds. Such a session is Apple's software
 * HEVC's again (VCPHEVC, which the capture library registers for the photographs): its encoder object -- made by the
 * factory it is registered with -- is made here and stood for: every call VideoToolbox makes of this encoder is made of it,
 * with the same words. Its class is the same layout as this file's (the report of the reading: the first ten places of the
 * derived class are the session's, the base class's the same nine), and where an object of the class keeps its vtable is
 * learned of an object of our own.
 *
 * (Run 577 stood for such a session with a compression session of VideoToolbox's own, made inside StartSession: VideoToolbox
 * calls an encoder with locks of its own taken, and the nested making waited for them -- the photograph never came, the movie
 * after it was never made, and the kernel hung on its way back (run 578). From inside the encoder nothing of VideoToolbox's is
 * called but its two doors of the encoder's own: VTEncoderSessionSetPixelBufferAttributes and VTEncoderSessionEmitEncodedFrame.)
 */

/* whether the kernel's encoder keeps buffers for a picture of this size */
bool
hakios_iris_encoder_takes(int32_t width, int32_t height)
{
	return width <= 2048 && height <= 1536;
}

/* the factory VCPHEVC is registered with (inject_capture.c): (codec type, allocator, the encoder's place) */
typedef OSStatus (*enc_factory_t)(CMVideoCodecType, CFAllocatorRef, CFTypeRef *);
extern bool hakios_vcp_hevc_registered(void);     /* (inject_capture.c: VCPHEVC is VideoToolbox's for 'hvc1') */
extern enc_factory_t hakios_vcp_hevc_create_instance(void);
static const struct enc_vtable g_enc_vtable;      /* (made below, after the calls: told of here for the learning of its place) */

/* where an object of the encoder class keeps the pointer of its vtable: in the object itself, or in the class its first word names */
static ptrdiff_t g_enc_vtable_at = -1;
static bool g_enc_vtable_in_class;

static void
enc_learn_vtable_place(CFTypeRef object)
{
	const void *const *words = (const void *const *)object;

	if (g_enc_vtable_at >= 0) {
		return;
	}
	for (unsigned i = 0; i < 32u; i++) {
		if (words[i] == (const void *)&g_enc_vtable) {
			g_enc_vtable_at = (ptrdiff_t)(i * sizeof(void *));
			g_enc_vtable_in_class = false;
			return;
		}
	}
	const void *const *of_class = (const void *const *)ENC_ADDRESS(words[0]);

	for (unsigned i = 0; i < 12u; i++) {
		if (of_class[i] == (const void *)&g_enc_vtable) {
			g_enc_vtable_at = (ptrdiff_t)(i * sizeof(void *));
			g_enc_vtable_in_class = true;
			return;
		}
	}
	enc_say("the place of the vtable in an encoder not found: a photograph could not be stood for\n");
}

/* the vtable of the software codec's encoder object, if it is laid out as ours is (else NULL: said) */
static const struct enc_vtable *
enc_vtable_of(CFTypeRef object)
{
	if (g_enc_vtable_at < 0) {
		return NULL;
	}
	const void *const *words = (const void *const *)object;
	const void *const *place = g_enc_vtable_in_class ? (const void *const *)ENC_ADDRESS(words[0]) : words;
	const struct enc_vtable *vtable = (const struct enc_vtable *)ENC_ADDRESS(place[g_enc_vtable_at / (ptrdiff_t)sizeof(void *)]);

	if ((uintptr_t)vtable < 0x100000000ull) {
		return NULL;
	}
	const struct enc_base_class *base = (const struct enc_base_class *)ENC_ADDRESS(vtable->base);
	const struct enc_class *derived = (const struct enc_class *)ENC_ADDRESS(vtable->derived);

	if ((uintptr_t)base < 0x100000000ull || (uintptr_t)derived < 0x100000000ull ||
	    base->version == 0 || base->version > 8u || derived->version == 0 || derived->version > 8u ||
	    derived->start_session == NULL || derived->encode_frame == NULL || derived->complete_frames == NULL ||
	    derived->copy_supported_property_dictionary == NULL || derived->set_properties == NULL ||
	    derived->prepare_to_encode_frames == NULL || base->invalidate == NULL || base->copy_property == NULL ||
	    base->set_property == NULL) {
		return NULL;
	}
	return vtable;
}

/* the software codec's encoder this one stands for: made as the session starts, with the lock held */
static OSStatus
enc_inner_make(struct iris_vt_encoder *enc)
{
	enc_factory_t create = hakios_vcp_hevc_create_instance();
	OSStatus status;

	if (create == NULL) {
		return kVTVideoEncoderNotAvailableNowErr;
	}
	status = create(kCMVideoCodecType_HEVC, kCFAllocatorDefault, &enc->inner);
	if (status != noErr) {
		enc->inner = NULL;
	} else {
		enc->inner_vtable = enc_vtable_of(enc->inner);
		if (enc->inner_vtable == NULL) {
			status = kVTVideoEncoderMalfunctionErr;
			CFRelease(enc->inner);
			enc->inner = NULL;
		}
	}
	enc_say("a session %dx%d: more than the kernel's encoder keeps buffers for -- Apple's software HEVC's encoder stands for it (%d)%s\n",
	    enc->width, enc->height, (int)status, g_enc_vtable_in_class ? ", its vtable in its class" : ", its vtable in it");
	return status;
}


/* ---- the calls of the class ---------------------------------------------------------------------------- */

/*
 * What pictures the encoder takes, told to VideoToolbox -- as Apple's does, as the session starts and as it is prepared --:
 * NV12, of the limited or the full range, of the session's size.
 */
static void
enc_tell_pictures(struct iris_vt_encoder *enc)
{
	int32_t limited = (int32_t)kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
	int32_t full = (int32_t)kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
	CFNumberRef formats[2] = {
		CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &limited),
		CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &full),
	};
	CFNumberRef width = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &enc->width);
	CFNumberRef height = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &enc->height);
	CFArrayRef list = CFArrayCreate(kCFAllocatorDefault, (const void **)formats, 2, &kCFTypeArrayCallBacks);
	CFDictionaryRef surface = CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0,
	    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	const void *keys[] = { kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferWidthKey, kCVPixelBufferHeightKey,
		kCVPixelBufferIOSurfacePropertiesKey };
	const void *values[] = { list, width, height, surface };
	CFDictionaryRef attributes = list != NULL && width != NULL && height != NULL && surface != NULL ?
	    CFDictionaryCreate(kCFAllocatorDefault, keys, values, 4, &kCFTypeDictionaryKeyCallBacks,
	        &kCFTypeDictionaryValueCallBacks) : NULL;
	OSStatus status = attributes != NULL ? VTEncoderSessionSetPixelBufferAttributes(enc->session, attributes) : memFullErr;

	enc_say("the pictures asked for: NV12 %dx%d (%d)\n", enc->width, enc->height, (int)status);
	if (attributes != NULL) {
		CFRelease(attributes);
	}
	if (list != NULL) {
		CFRelease(list);
	}
	if (width != NULL) {
		CFRelease(width);
	}
	if (height != NULL) {
		CFRelease(height);
	}
	if (surface != NULL) {
		CFRelease(surface);
	}
	for (unsigned i = 0; i < 2; i++) {
		if (formats[i] != NULL) {
			CFRelease(formats[i]);
		}
	}
}

static OSStatus
enc_start_session(CFTypeRef encoder, VTEncoderSessionRef session, CMVideoDimensions dimensions, CFAllocatorRef allocator)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);
	OSStatus status = noErr;

	if (enc == NULL || session == NULL) {
		return paramErr;
	}
	pthread_mutex_lock(&enc->lock);
	enc->session = session;
	enc->width = dimensions.width;
	enc->height = dimensions.height;
	if (enc->codec == IRIS_CODEC_HEVC && hakios_vcp_hevc_registered() && !hakios_iris_encoder_takes(enc->width, enc->height)) {
		status = enc_inner_make(enc);
		if (status == noErr) {
			/* the software codec's, asked as VideoToolbox would ask it with the same words */
			status = ENC_CALL(enc_slot_start_t, enc->inner_vtable->derived->start_session, enc->inner, session, dimensions, allocator);
		}
	} else {
		enc_say("a session %dx%d\n", dimensions.width, dimensions.height);
		enc_tell_pictures(enc);    /* (not where the software codec's encoder stands: the pictures go to it as they come) */
	}
	pthread_mutex_unlock(&enc->lock);
	return status;
}

static OSStatus
enc_prepare_to_encode_frames(CFTypeRef encoder)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);
	OSStatus status;

	if (enc == NULL) {
		return paramErr;
	}
	pthread_mutex_lock(&enc->lock);
	if (enc->inner != NULL) {
		status = ENC_CALL(enc_slot_prepare_t, enc->inner_vtable->derived->prepare_to_encode_frames, enc->inner);
	} else {
		enc_tell_pictures(enc);
		status = enc_open_kernel(enc);
	}
	pthread_mutex_unlock(&enc->lock);
	enc_say("prepared (%d)%s\n", (int)status, enc->inner != NULL ? ", by the software codec's encoder" : "");
	return status;
}

static OSStatus
enc_encode_frame(CFTypeRef encoder, void *frame_ref, CVImageBufferRef image_buffer, CMTime pts, CMTime duration,
    CFDictionaryRef frame_properties, void *info_flags_out)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);
	OSStatus status;
	OSType format;
	uint8_t *y, *uv;
	bool force_key;

	(void)info_flags_out;
	if (enc == NULL || image_buffer == NULL) {
		return paramErr;
	}
	pthread_mutex_lock(&enc->lock);
	if (enc->inner != NULL) {
		/* the software codec's encoder: the picture as it came, with the frame's token; what it gives it hands back itself */
		status = ENC_CALL(enc_slot_frame_t, enc->inner_vtable->derived->encode_frame, enc->inner, frame_ref, image_buffer, pts,
		    duration, frame_properties, info_flags_out);
		enc->frames_in++;
		if (enc->frames_in <= 3u) {
			enc_say("picture %llu given to the software codec's encoder (%d)\n", (unsigned long long)enc->frames_in, (int)status);
		}
		pthread_mutex_unlock(&enc->lock);
		return status;
	}
	status = enc_open_kernel(enc);
	if (status != noErr) {
		pthread_mutex_unlock(&enc->lock);
		VTEncoderSessionEmitEncodedFrame(enc->session, frame_ref, status, kVTEncodeInfo_FrameDropped, NULL);
		return status;
	}
	format = CFGetTypeID(image_buffer) == CVPixelBufferGetTypeID() ? CVPixelBufferGetPixelFormatType(image_buffer) : 0;
	if (format != kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange &&
	    format != kCVPixelFormatType_420YpCbCr8BiPlanarFullRange) {
		enc_say("a picture of a format there is no way with ('%c%c%c%c', %ux%u): not encoded\n", (format >> 24) & 0xff,
		    (format >> 16) & 0xff, (format >> 8) & 0xff, format & 0xff, CVPixelBufferGetWidth(image_buffer),
		    CVPixelBufferGetHeight(image_buffer));
		pthread_mutex_unlock(&enc->lock);
		VTEncoderSessionEmitEncodedFrame(enc->session, frame_ref, kVTVideoDecoderUnsupportedDataFormatErr,
		    kVTEncodeInfo_FrameDropped, NULL);
		return kVTVideoDecoderUnsupportedDataFormatErr;
	}
	if ((int32_t)CVPixelBufferGetWidth(image_buffer) != enc->width ||
	    (int32_t)CVPixelBufferGetHeight(image_buffer) != enc->height) {
		enc_say("a picture of %ux%u, the session's %dx%d: not encoded\n", CVPixelBufferGetWidth(image_buffer),
		    CVPixelBufferGetHeight(image_buffer), enc->width, enc->height);
		pthread_mutex_unlock(&enc->lock);
		VTEncoderSessionEmitEncodedFrame(enc->session, frame_ref, kVTVideoDecoderUnsupportedDataFormatErr,
		    kVTEncodeInfo_FrameDropped, NULL);
		return kVTVideoDecoderUnsupportedDataFormatErr;
	}
	if (enc->frames_in < 2u) {
		char properties[200] = "";

		enc_text(frame_properties, properties, sizeof(properties));
		enc_say("a picture given ('%c%c%c%c', the rows of %u and %u bytes, %u x %u) for %.3f s, of %.3f s; its properties: %s\n",
		    (format >> 24) & 0xff, (format >> 16) & 0xff, (format >> 8) & 0xff, format & 0xff,
		    CVPixelBufferGetBytesPerRowOfPlane(image_buffer, 0), CVPixelBufferGetBytesPerRowOfPlane(image_buffer, 1),
		    CVPixelBufferGetWidth(image_buffer), CVPixelBufferGetHeight(image_buffer),
		    pts.timescale != 0 ? (double)pts.value / (double)pts.timescale : 0.0,
		    duration.timescale != 0 ? (double)duration.value / (double)duration.timescale : 0.0,
		    properties[0] != '\0' ? properties : "none");
	}
	force_key = frame_properties != NULL &&
	    CFDictionaryGetValue(frame_properties, kVTEncodeFrameOptionKey_ForceKeyFrame) == kCFBooleanTrue;
	/* (run 576: the capture stack asks it as "EncoderForceKeyframe", VideoToolbox's own word being the other) */
	if (!force_key && CFDictionaryGetValue(frame_properties, CFSTR("EncoderForceKeyframe")) == kCFBooleanTrue) {
		force_key = true;
	}
	CVPixelBufferLockBaseAddress(image_buffer, kCVPixelBufferLock_ReadOnly);
	y = (uint8_t *)CVPixelBufferGetBaseAddressOfPlane(image_buffer, 0);
	uv = (uint8_t *)CVPixelBufferGetBaseAddressOfPlane(image_buffer, 1);
	if (y != NULL && uv != NULL) {
		status = encode_picture(enc, frame_ref, (uint64_t)(uintptr_t)y, (uint64_t)(uintptr_t)uv,
		    (uint32_t)CVPixelBufferGetBytesPerRowOfPlane(image_buffer, 0),
		    (uint32_t)CVPixelBufferGetBytesPerRowOfPlane(image_buffer, 1), pts, duration, force_key);
	} else {
		enc_say("a picture whose planes are not mapped: not encoded\n");
		status = kVTVideoEncoderMalfunctionErr;
		VTEncoderSessionEmitEncodedFrame(enc->session, frame_ref, status, kVTEncodeInfo_FrameDropped, NULL);
	}
	CVPixelBufferUnlockBaseAddress(image_buffer, kCVPixelBufferLock_ReadOnly);
	pthread_mutex_unlock(&enc->lock);
	return status;
}

/*
 * Every frame is handed back in the call that gave its picture, so nothing waits here: the kernel's stream is drained
 * (what the firmware holds comes out; in these sessions nothing does), as the end of a stream wants. VideoToolbox's
 * VTEncoderSessionEmitEncodedFrame gives a frame to the client for the token EncodeFrame was called with only.
 */
static OSStatus
enc_complete_frames(CFTypeRef encoder, void *complete_until)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);
	struct iris_encode_frame f;
	OSStatus status = noErr;

	(void)complete_until;
	if (enc == NULL) {
		return paramErr;
	}
	pthread_mutex_lock(&enc->lock);
	if (enc->inner != NULL) {
		status = ENC_CALL(enc_slot_complete_t, enc->inner_vtable->derived->complete_frames, enc->inner, complete_until);
		enc_say("the frames completed by the software codec's encoder (%d): %llu pictures given\n", (int)status,
		    (unsigned long long)enc->frames_in);
		pthread_mutex_unlock(&enc->lock);
		return status;
	}
	if (enc->opened_kernel) {
		for (unsigned i = 0; i < 64u && status == noErr; i++) {
			int error;

			memset(&f, 0, sizeof(f));
			f.session_id = enc->sid;
			f.flags = IRIS_ENC_DRAIN;
			f.out_user_addr = (uint64_t)(uintptr_t)enc->frame;
			f.out_room = (uint32_t)enc->frame_cap;
			error = ioctl(enc->fd, IRIS_IOC_ENCODE_FRAME, &f);
			if (error != 0) {
				enc_say("the frames not completed (%s)\n", strerror(errno));
				status = kVTVideoEncoderMalfunctionErr;
				break;
			}
			/* (a frame is given to VideoToolbox for the token EncodeFrame was called with, and only for such a one: a frame
			 * the drain would hold has none here; none does in these sessions, every frame being handed back in its call) */
			if (f.out_bytes != 0) {
				enc_say("a frame of %u bytes came at the drain: not given (it has no token)\n", f.out_bytes);
			}
			if ((f.flags & IRIS_ENC_DRAINED) != 0) {
				break;
			}
		}
	}
	enc_say("the frames completed (%d): %llu pictures, %llu frames\n", (int)status, (unsigned long long)enc->frames_in,
	    (unsigned long long)enc->frames_out);
	pthread_mutex_unlock(&enc->lock);
	return status;
}

static OSStatus
enc_copy_supported_property_dictionary(CFTypeRef encoder, CFDictionaryRef *out)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);

	if (enc == NULL || out == NULL) {
		return paramErr;
	}
	if (enc->inner != NULL) {
		return ENC_CALL(enc_slot_supported_t, enc->inner_vtable->derived->copy_supported_property_dictionary, enc->inner, out);
	}
	return enc_supported_properties(out);
}

struct enc_apply {
	OSStatus                status;
	struct iris_vt_encoder  *enc;
};

static void
property_applier(const void *key, const void *value, void *context)
{
	struct enc_apply *apply = (struct enc_apply *)context;

	if (apply->status == noErr) {
		apply->status = enc_set_property(apply->enc, (CFStringRef)key, (CFTypeRef)value);
	}
}

/* the properties as a dictionary (VideoToolbox's way of a set of them): each as set_property has it */
static OSStatus
enc_set_properties(CFTypeRef encoder, CFDictionaryRef property_dictionary)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);
	struct enc_apply apply = { noErr, enc };

	if (enc == NULL || property_dictionary == NULL) {
		return paramErr;
	}
	pthread_mutex_lock(&enc->lock);
	CFDictionaryApplyFunction(property_dictionary, property_applier, &apply);
	pthread_mutex_unlock(&enc->lock);
	return apply.status;
}

static OSStatus
enc_begin_pass(CFTypeRef encoder, uint32_t begin_pass_flags, void *x2)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);

	(void)x2;
	if (enc == NULL) {
		return paramErr;
	}
	return kVTPropertyNotSupportedErr;    /* (no pass is made but the one: a multi-pass session is not here) */
}

static OSStatus
enc_end_pass(CFTypeRef encoder, Boolean *further_passes_requested_out, void *x2)
{
	(void)encoder;
	(void)x2;
	if (further_passes_requested_out != NULL) {
		*further_passes_requested_out = false;
	}
	return kVTPropertyNotSupportedErr;
}

/* ---- the base class ------------------------------------------------------------------------------------- */

static OSStatus
enc_base_invalidate(CFTypeRef encoder)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);

	if (enc == NULL) {
		return noErr;
	}
	pthread_mutex_lock(&enc->lock);
	if (enc->inner != NULL) {
		ENC_CALL(enc_base_invalidate_t, enc->inner_vtable->base->invalidate, enc->inner);
	}
	enc_close_kernel(enc);
	pthread_mutex_unlock(&enc->lock);
	return noErr;
}

static void
enc_base_finalize(CFTypeRef encoder)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);

	if (enc == NULL) {
		return;
	}
	if (enc->inner != NULL) {
		CFRelease(enc->inner);
		enc->inner = NULL;
	}
	enc_close_kernel(enc);
	if (enc->format != NULL) {
		CFRelease(enc->format);
		enc->format = NULL;
	}
	free(enc->frame);
	free(enc->sample);
	enc->frame = NULL;
	enc->sample = NULL;
	if (enc->fd >= 0) {
		close(enc->fd);
		enc->fd = -1;
	}
	if (enc->lock_init) {
		pthread_mutex_destroy(&enc->lock);
		enc->lock_init = false;
	}
}

static CFStringRef
enc_base_copy_debug_description(CFTypeRef encoder)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);

	return CFStringCreateWithFormat(kCFAllocatorDefault, NULL, CFSTR("<HakiosIrisEncoder %p sid=%u %dx%d>"), enc,
	    enc ? enc->sid : 0u, enc ? enc->width : 0, enc ? enc->height : 0);
}

static OSStatus
enc_base_copy_property(CFTypeRef encoder, CFStringRef key, CFAllocatorRef allocator, void *out_val)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);

	(void)allocator;
	if (enc == NULL) {
		return paramErr;
	}
	pthread_mutex_lock(&enc->lock);
	OSStatus status = enc_copy_property(enc, key, out_val);

	pthread_mutex_unlock(&enc->lock);
	return status;
}

static OSStatus
enc_base_set_property(CFTypeRef encoder, CFStringRef key, CFTypeRef val)
{
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(encoder);
	OSStatus status;

	if (enc == NULL) {
		return paramErr;
	}
	pthread_mutex_lock(&enc->lock);
	status = enc_set_property(enc, key, val);
	pthread_mutex_unlock(&enc->lock);
	return status;
}

static const struct enc_base_class g_enc_base_class = {
	1, sizeof(struct iris_vt_encoder), NULL, enc_base_invalidate, enc_base_finalize, enc_base_copy_debug_description,
	enc_base_copy_property, enc_base_set_property, NULL, NULL,
};

static const struct enc_class g_enc_class = {
	3, enc_start_session, enc_encode_frame, enc_complete_frames, enc_copy_supported_property_dictionary, enc_set_properties,
	NULL, enc_prepare_to_encode_frames, enc_begin_pass, enc_end_pass,
	NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
};

static const struct enc_vtable g_enc_vtable = { NULL, &g_enc_base_class, &g_enc_class };

/* ---- the making of an encoder, and the registration ----------------------------------------------------- */

static OSStatus
iris_encoder_create_instance(CMVideoCodecType codec_type, CFAllocatorRef allocator, CFTypeRef *out_encoder)
{
	CFTypeRef obj = NULL;
	OSStatus status;

	if (out_encoder == NULL) {
		return paramErr;
	}
	*out_encoder = NULL;
	if (codec_type != kCMVideoCodecType_H264 && codec_type != kCMVideoCodecType_HEVC) {
		return kVTCouldNotFindVideoEncoderErr;
	}
	status = CMDerivedObjectCreate(allocator, &g_enc_vtable, VTVideoEncoderGetClassID(), &obj);
	if (status != noErr || obj == NULL) {
		enc_say("an encoder not made (%d)\n", (int)status);
		return status != noErr ? status : memFullErr;
	}
	enc_learn_vtable_place(obj);
	struct iris_vt_encoder *enc = (struct iris_vt_encoder *)CMBaseObjectGetDerivedStorage(obj);

	memset(enc, 0, sizeof(*enc));
	pthread_mutex_init(&enc->lock, NULL);
	enc->lock_init = true;
	enc->fd = open("/dev/hakios-iris", O_RDWR | O_CLOEXEC);
	enc->codec = codec_type == kCMVideoCodecType_HEVC ? IRIS_CODEC_HEVC : IRIS_CODEC_H264;
	enc->bitrate = 12000000u;
	enc->fps = 30u;
	enc->gop_seconds = 1.0;
	enc->realtime = true;
	enc_say("an encoder of %s made\n", enc->codec == IRIS_CODEC_HEVC ? "HEVC" : "H.264");
	*out_encoder = obj;
	return noErr;
}

/*
 * Registered where the tablet's encoder is up (the kernel's IRIS_IOC_GET_INFO says IRIS_INFO_HW_READY: the decoder's
 * bringing up is the encoder's): 'avc1' and 'hvc1', accelerated by hardware. Called once the capture library is in
 * cameracaptured.
 * What is said of the encoder is what Apple's own plug-in says of its in VTRegisterVideoEncoderWithInfo: that it is
 * accelerated by hardware, and the name of its implementation.
 */
void
hakios_register_iris_encoder(void)
{
	const void *keys[2] = { kVTVideoEncoder_IsHardwareAccelerated, CFSTR("CMClassImplementationID") };
	const void *values[2] = { kCFBooleanTrue, CFSTR("com.hakios.videotoolbox.videoencoder.avc1") };
	struct iris_device_info info;
	CFDictionaryRef description;
	int fd, status;

	fd = open("/dev/hakios-iris", O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		enc_say("no /dev/hakios-iris: no encoder registered\n");
		return;
	}
	memset(&info, 0, sizeof(info));
	status = ioctl(fd, IRIS_IOC_GET_INFO, &info);
	close(fd);
	if (status != 0 || (info.flags & IRIS_INFO_HW_READY) == 0) {
		enc_say("the VPU is not up (status %d, flags %#x): no encoder registered\n", status, info.flags);
		return;
	}
	enc_say("registering the encoder for 'avc1' and 'hvc1', accelerated by hardware\n");
	CMVideoCodecType codecs[2] = { kCMVideoCodecType_H264, kCMVideoCodecType_HEVC };
	const char *names[2] = { "avc1", "hvc1" };

	for (unsigned i = 0; i < 2; i++) {
		values[1] = i == 0 ? CFSTR("com.hakios.videotoolbox.videoencoder.avc1") : CFSTR("com.hakios.videotoolbox.videoencoder.hvc1");
		description = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 2, &kCFTypeDictionaryKeyCallBacks,
			&kCFTypeDictionaryValueCallBacks);
		status = description != NULL ? VTRegisterVideoEncoderWithInfo(codecs[i], description, iris_encoder_create_instance) : memFullErr;
		enc_say("the tablet's %s encoder registered for '%s': %d%s\n", i == 0 ? "H.264" : "HEVC", names[i], status,
			status == noErr ? "" : " (NOT REGISTERED)");
		if (description != NULL) {
			CFRelease(description);
		}
		if (status == noErr) {
			g_enc_registered = true;
		}
	}
}

/* Whether a registration above took: the capture library's interposing of the sessions' creation asks (inject_capture.c). */
bool
hakios_iris_encoder_registered(void)
{
	return g_enc_registered;
}
