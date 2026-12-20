/*
 * Character device /dev/hakios-iris for the Alldocube U880's video decoder (Qualcomm's Iris, VPU 3.3) -- and, since
 * 2026-12-13, its encoder on the same firmware (IRIS_IOC_ENC_OPEN, IRIS_IOC_ENCODE_FRAME: iris_enc.inc) -- as the
 * reference port's is (its feature "video-iris", where hardware decode was seen working on a VPU 3.5): the
 * ioctl set, the one lock and the lazy bring-up are its; what the hardware is told is iris_hw.c's, for this tablet.
 * Registration and open() perform zero hardware or firmware accesses; hardware bring-up runs lazily on ioctl
 * under iris_lock.
 */
#ifndef HAKIOS_IRIS_HOST_TEST
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/errno.h>
#include <sys/ioccom.h>
#include <sys/proc.h>
#include "board.h"              /* which board this is and what it has (the feature) */
#endif

#include "iris_private.h"

/* (iokit/MiniIOSurface.cpp, of every board: who holds the surfaces of a height) */
extern uint32_t MiniIOSurfaceHeldElsewhere(uint32_t height, pid_t self);

struct iris_controller g_iris;

#ifndef HAKIOS_IRIS_HOST_TEST
static LCK_GRP_DECLARE(iris_lck_grp, "hakios-iris");
static LCK_MTX_DECLARE(iris_lock, &iris_lck_grp);

static void
iris_lock_acquire(void)
{
	lck_mtx_lock(&iris_lock);
}

static void
iris_lock_release(void)
{
	lck_mtx_unlock(&iris_lock);
}

static int
iris_caller_pid(struct proc *p)
{
	return p != NULL ? proc_pid(p) : 0;
}
#endif /* !HAKIOS_IRIS_HOST_TEST */

static int
iris_dev_open(dev_t dev __unused, int flags __unused, int devtype __unused, struct proc *p __unused)
{
	return 0;
}

static int
iris_dev_close(dev_t dev __unused, int flags __unused, int devtype __unused, struct proc *p)
{
	int pid = iris_caller_pid(p);
	int error = 0;

	iris_lock_acquire();
	for (uint32_t i = 0; i < IRIS_MAX_SESSIONS; i++) {
		struct iris_session *s = &g_iris.sessions[i];
		if (s->active && (pid == 0 || s->owner_pid == pid)) {
			int result = iris_hfi_session_close(s);
			if (result == 0) memset(s, 0, sizeof(*s));
			else {
				if (error == 0) error = result;
				iris_say("device close retained slot=%u error=%d\n", s->session_id, result);
			}
		}
	}
	iris_lock_release();
	return error;
}

static int
iris_ioctl_get_info(struct iris_device_info *info)
{
	struct iris_device_info out;

	memset(&out, 0, sizeof(out));
	out.version = IRIS_ABI_VERSION;
	out.flags = IRIS_INFO_DEV_PRESENT;
	out.max_width = IRIS_MAX_WIDTH;
	out.max_height = IRIS_MAX_HEIGHT;

	if (iris_hw_probe_firmware()) {
		out.flags |= IRIS_INFO_FW_PRESENT;
		out.fw_size = g_iris.fw_size;
	}
	if (iris_hw_ensure_ready()) {
		out.flags |= IRIS_INFO_HW_READY;
		out.codecs_mask = IRIS_CODEC_MASK_H264 | IRIS_CODEC_MASK_HEVC | IRIS_CODEC_MASK_VP9 | IRIS_CODEC_MASK_AV1;
	}
	*info = out;
	return 0;
}

static int
iris_ioctl_open_session(struct iris_session_params *params, int pid)
{
	if (!iris_codec_is_decoder(params->codec_type) ||
	    params->width < IRIS_MIN_DIM || params->width > IRIS_MAX_WIDTH ||
	    params->height < IRIS_MIN_DIM || params->height > IRIS_MAX_HEIGHT) {
		return EINVAL;
	}
	/*
	 * (2026-12-18, the Alldocube U880) An AV1 session is refused unless iris_av1=1: the tablet's video firmware (video-firmware.3.4-83d88af,
	 * built 2024-07-24) cannot make one -- the codec's packet alone it takes, and any second packet is fatal to it ("Err_Fatal -
	 * venus_c2_parsing.c:1547": 752, 778, 785-788), and the tablet's own Android registers no hardware AV1 decoder with it. Tried all the same,
	 * the firmware dies and is brought up again (iris_hw_revive()).
	 */
	if (params->codec_type == IRIS_CODEC_AV1 && !iris_av1_permitted()) {
		iris_say("an AV1 session is refused: the tablet's firmware of 2024-07-24 cannot make one (iris_av1=1 tries all the same)\n");
		return EOPNOTSUPP;
	}
	if (!iris_hw_ensure_ready()) {
		return EOPNOTSUPP;
	}

	struct iris_session *slot = NULL;
	uint32_t sid = 0;
	for (uint32_t i = 0; i < IRIS_MAX_SESSIONS; i++) {
		if (!g_iris.sessions[i].active) {
			slot = &g_iris.sessions[i];
			sid = i + 1u;
			break;
		}
	}
	if (slot == NULL) {
		return EBUSY;
	}

	memset(slot, 0, sizeof(*slot));
	slot->session_id = sid;
	slot->codec_type = params->codec_type;
	slot->width = params->width;
	slot->height = params->height;
	slot->owner_pid = pid;
	/* Reserve the slot before OPEN publishes any session or DMA addresses. */
	slot->active = true;

	int err = iris_hfi_session_open(slot);
	if (err != 0) {
		int cleanup = iris_hfi_session_close(slot);
		if (cleanup == 0) memset(slot, 0, sizeof(*slot));
		else iris_say("open cleanup retained slot=%u open_error=%d close_error=%d\n", sid, err, cleanup);
		return cleanup != 0 ? cleanup : err;
	}
	params->session_id = sid;
	return 0;
}

static int
iris_ioctl_enc_open(struct iris_enc_params *params, int pid)
{
	if ((params->codec_type != IRIS_CODEC_H264 && params->codec_type != IRIS_CODEC_HEVC) ||
		    params->width < IRIS_MIN_DIM || params->width > IRIS_MAX_WIDTH ||
		    params->height < IRIS_MIN_DIM || params->height > IRIS_MAX_HEIGHT ||
		    (params->width & 1u) != 0 || (params->height & 1u) != 0 || params->rate_control > 1u) {
		return EINVAL;
	}
	if (!iris_hw_ensure_ready()) {
		return EOPNOTSUPP;
	}

	struct iris_session *slot = NULL;
	uint32_t sid = 0;
	for (uint32_t i = 0; i < IRIS_MAX_SESSIONS; i++) {
		if (!g_iris.sessions[i].active) {
			slot = &g_iris.sessions[i];
			sid = i + 1u;
			break;
		}
	}
	if (slot == NULL) {
		return EBUSY;
	}

	memset(slot, 0, sizeof(*slot));
	slot->session_id = sid;
	slot->encoder = true;
	slot->codec_type = params->codec_type;
	slot->width = params->width;
	slot->height = params->height;
	slot->owner_pid = pid;
	/* (what was not asked is Linux's default: 30 frames a second, 20 Mbit/s, a key frame every 59 pictures) */
	slot->frame_rate = params->frame_rate != 0 && params->frame_rate <= 240u ? params->frame_rate : 30u;
	slot->bitrate = params->bitrate != 0 ? params->bitrate : 20000000u;
	slot->gop = params->gop != 0 ? params->gop : 59u;
	slot->rate_control = params->rate_control;
	slot->enc_poll_us = params->poll_us;
	slot->enc_spin_us = params->spin_us < 100000u ? params->spin_us : 0u;
	slot->active = true;

	int err = iris_hfi_enc_open(slot);
	if (err != 0) {
		int cleanup = iris_hfi_session_close(slot);
		if (cleanup == 0) memset(slot, 0, sizeof(*slot));
		else iris_say("encoder open cleanup retained slot=%u open_error=%d close_error=%d\n", sid, err, cleanup);
		return cleanup != 0 ? cleanup : err;
	}
	params->session_id = sid;
	return 0;
}

static struct iris_session *
iris_find_session(uint32_t session_id)
{
	if (session_id == 0 || session_id > IRIS_MAX_SESSIONS) {
		return NULL;
	}
	struct iris_session *s = &g_iris.sessions[session_id - 1u];
	return s->active ? s : NULL;
}

static int
iris_dev_ioctl(dev_t dev __unused, u_long cmd, caddr_t data, int flags __unused, struct proc *p)
{
	if (data == NULL) {
		switch (cmd) {
		case IRIS_IOC_GET_INFO:
		case IRIS_IOC_OPEN_SESSION:
		case IRIS_IOC_DECODE_FRAME:
		case IRIS_IOC_FLUSH_SESSION:
		case IRIS_IOC_CLOSE_SESSION:
		case IRIS_IOC_CYCLE:
		case IRIS_IOC_HELD:
		case IRIS_IOC_ENC_OPEN:
		case IRIS_IOC_ENCODE_FRAME:
			return EINVAL;
		default:
			return ENOTTY;
		}
	}

	int err = 0;
	iris_lock_acquire();
	switch (cmd) {
	case IRIS_IOC_GET_INFO:
		err = iris_ioctl_get_info((struct iris_device_info *)data);
		break;
	case IRIS_IOC_OPEN_SESSION:
		err = iris_ioctl_open_session((struct iris_session_params *)data, iris_caller_pid(p));
		break;
	case IRIS_IOC_DECODE_FRAME: {
		struct iris_decode_frame *req = (struct iris_decode_frame *)data;
		struct iris_session *s = iris_find_session(req->session_id);
		err = (s != NULL && !s->encoder) ? iris_hfi_decode_frame(s, req) : EINVAL;
		break;
	}
	case IRIS_IOC_ENC_OPEN:
		err = iris_ioctl_enc_open((struct iris_enc_params *)data, iris_caller_pid(p));
		break;
	case IRIS_IOC_ENCODE_FRAME: {
		struct iris_encode_frame *req = (struct iris_encode_frame *)data;
		struct iris_session *s = iris_find_session(req->session_id);
		err = (s != NULL && s->encoder) ? iris_hfi_encode_frame(s, req) : EINVAL;
		break;
	}
	case IRIS_IOC_FLUSH_SESSION: {
		uint32_t sid = *(const uint32_t *)data;
		struct iris_session *s = iris_find_session(sid);
		err = (s != NULL) ? iris_hfi_session_flush(s) : EINVAL;
		break;
	}
	case IRIS_IOC_CLOSE_SESSION: {
		uint32_t sid = *(const uint32_t *)data;
		struct iris_session *s = iris_find_session(sid);
		if (s == NULL) {
			err = EINVAL;
		} else {
			err = iris_hfi_session_close(s);
			if (err == 0) memset(s, 0, sizeof(*s));
			else iris_say("ioctl close retained slot=%u error=%d\n", sid, err);
		}
		break;
	}
	case IRIS_IOC_CYCLE: {
		/* (put away as on the way back and up again, while the system runs: no session is to be open) */
		bool busy = false;
		for (uint32_t i = 0; i < IRIS_MAX_SESSIONS; i++) {
			busy = busy || g_iris.sessions[i].active;
		}
		if (busy) {
			err = EBUSY;
			break;
		}
		err = iris_hw_cycle(*(const uint32_t *)data) ? 0 : EIO;
		break;
	}
	case IRIS_IOC_HELD: {
		/* (how many surfaces of a height are held by others: the plug-in holds its next picture back while too many are) */
		struct iris_held *held = (struct iris_held *)data;

		held->count = MiniIOSurfaceHeldElsewhere(held->height, proc_selfpid());
		break;
	}
	default:
		err = ENOTTY;
		break;
	}
	iris_lock_release();
	return err;
}

/*
 * A run's way out, while the system is still whole (loader_return_timer: after the modem's stop): the device's lock
 * is held, that no session's call is under it, and the decoder is put away (iris_hw_put_away_early()).
 */
void
hakios_iris_stop(void)
{
	if (!g_iris.rails_voted && !g_iris.smmu_owned && g_iris.reached == 0) {
		return;
	}
	iris_lock_acquire();
	iris_hw_put_away_early();
	iris_lock_release();
}

static const struct cdevsw iris_cdevsw = {
	.d_open = iris_dev_open,
	.d_close = iris_dev_close,
	.d_read = eno_rdwrt,
	.d_write = eno_rdwrt,
	.d_ioctl = iris_dev_ioctl,
	.d_stop = eno_stop,
	.d_reset = eno_reset,
	.d_select = eno_select,
	.d_mmap = eno_mmap,
	.d_strategy = eno_strat,
	.d_type = 0
};

static void iris_register(void);

/*
 * The node must be there before the first process could ask (the VideoToolbox plugin's constructor probes it): this is
 * called where the tree's other drivers make theirs, once /dev is there (drivers.c), so it is made at once.
 */
void
hakios_iris_init(void)
{
	if (hakios_board() == NULL || !hakios_board_has(HAKIOS_HAS_VIDEO_IRIS)) {
		return;             /* this board's board.dts does not list "video-iris" */
	}
	if (hakios_board()->iris.mmio == 0 || hakios_board()->iris.video_cc == 0 || hakios_board()->iris.video_mem == 0 ||
	    hakios_board()->iris.video_mem_size == 0 || hakios_board()->clocks.gcc == 0 || hakios_board()->smmu.apps == 0 ||
	    hakios_board()->rpmh.rsc == 0) {
		iris_say("the SoC file does not say where the decoder's blocks, the SoC's clock controller, the apps SMMU or the"
		    " sequencer are (iris { }, clocks { }, smmu { }, rpmh { })\n");
		return;
	}
	iris_register();
}

static void
iris_register(void)
{
	static bool initialized = false;
	if (initialized) {
		return;
	}
	initialized = true;

	iris_say("registering the decoder's device (/dev/hakios-iris)\n");

	int major = cdevsw_add(-1, &iris_cdevsw);
	if (major >= 0) {
		if (devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "hakios-iris") != NULL) {
			iris_say("/dev/hakios-iris created successfully\n");
		} else {
			iris_say("warning: failed to create devfs node /dev/hakios-iris\n");
		}
	} else {
		iris_say("warning: failed to allocate cdevsw major for iris\n");
	}
}

