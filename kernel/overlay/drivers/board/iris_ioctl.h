/*
 * Public ioctl ABI for SM8750 Iris VPU v3.5 (/dev/hakios-iris).
 */
#ifndef _SYS_HAKIOS_IRIS_H_
#define _SYS_HAKIOS_IRIS_H_

#include <stdint.h>
#include <sys/ioccom.h>

#define IRIS_ABI_VERSION        1u

#define IRIS_CODEC_H264         1u      /* 'avc1' */
#define IRIS_CODEC_HEVC         2u      /* 'hvc1' / 'hev1' */

/*
 * VP9 and AV1 (2026-12-17), by the numbers the firmware gives them (HFI_CODEC_DECODE_VP9, HFI_CODEC_DECODE_AV1). A frame
 * given to the decoder is the codec's own bytes: for VP9 the frame (a superframe as one), for AV1 the temporal unit, its OBUs
 * with their sizes as an IVF or a WebM has them. The firmware reads the headers itself -- as Linux's iris has it, which has
 * no control of a VP9 or an AV1 frame's: nothing is told of them here.
 */
#define IRIS_CODEC_VP9          5u      /* 'vp09' */
#define IRIS_CODEC_AV1          7u      /* 'av01' */

#define IRIS_CODEC_MASK_H264    (1u << IRIS_CODEC_H264)
#define IRIS_CODEC_MASK_HEVC    (1u << IRIS_CODEC_HEVC)
#define IRIS_CODEC_MASK_VP9     (1u << IRIS_CODEC_VP9)
#define IRIS_CODEC_MASK_AV1     (1u << IRIS_CODEC_AV1)

#define IRIS_INFO_DEV_PRESENT   0x01u
#define IRIS_INFO_FW_PRESENT    0x02u
#define IRIS_INFO_HW_READY      0x04u

#define IRIS_FRAME_DECODED      0x01u
#define IRIS_FRAME_CORRUPT      0x02u    /* Damaged returned out_tag; output planes are untouched. */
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
	uint32_t codec_type;    /* IRIS_CODEC_* */
	uint32_t width;
	uint32_t height;
	uint32_t session_id;    /* Out: 1..IRIS_MAX_SESSIONS */
};

struct iris_decode_frame {
	uint32_t session_id;
	uint32_t input_len;
	uint64_t input_user_addr;
	uint64_t in_tag;        /* In: opaque caller frame tag echoed into HFI timestamp */
	uint64_t out_tag;       /* Out: caller frame tag from emitted HFI_BUFFER_RAW */
	uint64_t out_user_y;    /* Userland CVPixelBuffer plane 0 (Y) */
	uint64_t out_user_uv;   /* Userland CVPixelBuffer plane 1 (UV) */
	uint32_t out_stride;    /* In: userland destination bytesPerRow; Out: active row stride */
	uint32_t flags;         /* In: DRAIN / POLL; Out: DECODED / CORRUPT / NEED_MORE (mutually exclusive). */
};

#define IRIS_IOC_OPEN_SESSION   _IOWR('V', 1, struct iris_session_params)
#define IRIS_IOC_DECODE_FRAME   _IOWR('V', 2, struct iris_decode_frame)
#define IRIS_IOC_CLOSE_SESSION  _IOW('V', 3, uint32_t)
#define IRIS_IOC_GET_INFO       _IOR('V', 4, struct iris_device_info)
#define IRIS_IOC_FLUSH_SESSION  _IOW('V', 5, uint32_t)
#define IRIS_IOC_CYCLE         _IOW('V', 6, uint32_t)   /* a word: 1, each step of the put-away said two seconds before */
#define IRIS_IOC_HELD          _IOWR('V', 7, struct iris_held)

/* How many surfaces of a height (the pictures of a session) are held by others: by another program or by the kernel (a
 * swap, a GPU buffer). The plug-in asks before it takes a picture out, and holds the next one back while too many are
 * out (2026-12-10). */
struct iris_held {
	uint32_t height;        /* In: the height of the session's pictures */
	uint32_t count;         /* Out: the surfaces of that height held elsewhere */
};

/*
 * The encoder (2026-12-13, the Alldocube U880): a session that makes a bitstream -- H.264 or HEVC -- of the pictures given
 * to it one by one, on the decoder's firmware (drivers/board/iris_enc.inc). Its structures and numbers are new: everything
 * above is as it was, that a program built against the decoder's header keeps working.
 */
#define IRIS_ENC_KEY_FRAME     0x01u    /* In: the picture given is to begin a key frame */
#define IRIS_ENC_DRAIN         0x02u    /* In: no picture: the last was given, and what the firmware holds is to come out */
#define IRIS_ENC_IS_KEY_FRAME  0x04u    /* Out: the frame that came is a key frame (the firmware's word of its picture) */
#define IRIS_ENC_DRAINED       0x08u    /* Out: the stream's last frame came */
#define IRIS_ENC_OVERFLOW      0x10u    /* Out: the frame had more bytes than out_room: what there was room for is copied */

struct iris_enc_params {
	uint32_t codec_type;    /* In: IRIS_CODEC_* */
	uint32_t width;         /* In: the picture encoded, even numbers of pixels */
	uint32_t height;
	uint32_t frame_rate;    /* In: a second (0: 30) */
	uint32_t bitrate;       /* In: bits a second (0: 20,000,000) */
	uint32_t gop;           /* In: pictures between key frames (0: the firmware's own) */
	uint32_t rate_control;  /* In: 0 towards a mean rate (VBR), 1 constant (CBR) */
	uint32_t poll_us;      /* In: a diagnostic: the sleep between the looks for the firmware's answers (0: a quarter of a
	                         * millisecond, woken from on time; 0x80000000: as the calling thread's timers are woken; 0x40000000:
	                         *   each frame's times said in the kernel's log) */
	uint32_t spin_us;      /* In: a diagnostic: how long looked without sleeping first, after a picture is given */
	uint32_t session_id;    /* Out: 1..IRIS_MAX_SESSIONS */
};

struct iris_encode_frame {
	uint32_t session_id;
	uint32_t flags;         /* In: KEY_FRAME / DRAIN; Out: IS_KEY_FRAME / DRAINED / OVERFLOW */
	uint64_t in_tag;        /* In: the picture's tag */
	uint64_t out_tag;       /* Out: the tag of the picture the frame that came was made of */
	uint64_t in_user_y;     /* In: the picture: Y, then (in_user_uv) U and V interleaved, 8 bit, a row of in_stride bytes */
	uint64_t in_user_uv;
	uint32_t in_stride;     /* In: the bytes a row of the Y plane (not less than the width; 0: the width) */
	uint32_t out_bytes;     /* Out: the frame's bytes copied */
	uint64_t out_user_addr; /* Out: where they are copied */
	uint32_t out_room;      /* In: the bytes there is room for there */
	uint32_t out_type;      /* Out: the firmware's type of the frame's picture (1 IDR, 2 P, 4 B, 8 I, 0x10 CRA, 0x20 BLA; 0: not said) */
	uint64_t in_time_us;    /* In: the picture's time from the stream's first, in microseconds, as the firmware's rate control reads the pictures' times
	                         * (0: the picture's number at the session's frame rate). The tag in_tag is not the firmware's: it comes back by its own. */
	uint32_t in_stride_uv;  /* In: the bytes a row of the U and V plane (not less than the width; 0: as in_stride) */
	uint32_t reserved0;      /* zero */
};

#define IRIS_IOC_ENC_OPEN       _IOWR('V', 8, struct iris_enc_params)
#define IRIS_IOC_ENCODE_FRAME   _IOWR('V', 9, struct iris_encode_frame)

#ifdef KERNEL
void hakios_iris_init(void);
#endif

#endif /* _SYS_HAKIOS_IRIS_H_ */
