/*
 * The encoder: a session that makes a bitstream -- H.264 or HEVC -- of the pictures given to it one by one, on the
 * decoder's firmware, queues and device (2026-12-13, the Alldocube U880). What the firmware is told, and in what order, is
 * what Linux's iris driver tells it (iris_venc.c, iris_hfi_gen2_command.c and iris_hfi_gen2.c of the mainline tree in the
 * workspace); the tablet's directory has it written out (tools/chain/NOTES-ENC.md). The pictures go in on HFI_PORT_RAW
 * (HFI_BUFFER_RAW) and the bitstream comes out on HFI_PORT_BITSTREAM (HFI_BUFFER_BITSTREAM): the decoder's ports, the
 * other way round. Included by iris_hfi.c below its message reader, that these use it.
 */

/* ---- the internal buffers: Linux's formulas for a VPU 3.3 (iris_vpu_buffer.c: the hfi_buffer_*_enc) ---------------- */
/* Eight bit pictures, one reference, no B pictures and no long-term ones (two pictures' worth of motion vectors), and the
 * pipe count the tablet's two where a formula has one. */

/* the bytes a frame's bitstream may take (size_bin_bitstream_enc): three a pixel, twice that below 720p, a quarter of it
 * from 720p to 4K and an eighth above, five quarters of it for ten bit's sake, and twice again where no rate is kept */
static uint32_t
iris_enc_frame_size(uint32_t w, uint32_t h, uint32_t rc)
{
	uint32_t mbs = iris_align(iris_align(h, 32u), 16u) * iris_align(iris_align(w, 32u), 16u) / 256u;
	uint32_t size = w * h * 3u;

	if (mbs < 3680u) {
		size <<= 1;
	} else if (mbs <= 36864u) {
		size >>= 2;
	} else {
		size >>= 3;
	}
	if (rc == 2u || rc == 3u) size <<= 1;
	return iris_align(size * 5u / 4u, 4096u);
}

/* the bitstream's working room (hfi_buffer_bin_enc): two passes keep three buffers of it, one pass a single one of the
 * coded picture's bytes; each is the two pipes' share with the SAO's added */
static uint32_t
iris_enc_bin_size(uint32_t w, uint32_t h, uint32_t lcu, uint32_t stage, uint32_t rc)
{
	uint32_t bitstream = iris_align(iris_enc_frame_size(w, h, rc), 256u);
	uint32_t count, bitbin;

	if (stage == 2u) {
		count = 3u;
		bitbin = iris_align(bitstream * 17u / 10u, 256u);
	} else {
		count = 1u;
		bitbin = iris_align(iris_align(w, lcu) * iris_align(h, lcu) * 3u, 256u);
	}
	uint32_t sao = 64u * (((w + 32u) * (h + 32u)) >> 10) + 384u;

	bitbin = iris_align(sao + iris_align(bitbin, 256u), 256u);
	return iris_align(bitbin * IRIS_VPP_PIPES, 256u) * count + 512u;
}

/* the motion vectors of two pictures and the rate control's of six (hfi_buffer_comv_enc) */
static uint32_t
iris_enc_comv_size(uint32_t w, uint32_t h, uint32_t lcu, uint32_t hevc)
{
	uint32_t wl = (w + lcu - 1u) / lcu, hl = (h + lcu - 1u) / lcu, lcus = wl * hl;
	uint32_t mw = (w + 15u) >> 4, mh = (h + 15u) >> 4;
	uint32_t mv = hevc ? 16u * ((lcus << 2) + 32u) : 3u * 16u * (lcus + 32u);
	uint32_t rc = ((mw + 7u) >> 3) * 16u * 2u * mh;

	return iris_align(mv, 256u) * 2u + iris_align(rc, 256u) * 6u;
}

/* the slices', the rate control's and the rest (hfi_buffer_non_comv_enc) */
static uint32_t
iris_enc_non_comv_size(uint32_t w, uint32_t h, uint32_t lcu, uint32_t hevc)
{
	uint32_t wl = (w + lcu - 1u) / lcu, hl = (h + lcu - 1u) / lcu, lcus = wl * hl;
	uint32_t wc = wl * lcu, hc = hl * lcu;
	uint32_t lcumb = hl * ((wc + lcu * 8u) / lcu);
	uint32_t rc = 256u + 16u * (14u + (((hc >> (hevc ? 5u : 4u)) + 7u) >> 3));

	rc = iris_align(rc * 11u, 256u) * IRIS_VPP_PIPES;
	rc = iris_align(rc, 512u) * 6u;
	return iris_align(256u + (lcus << 4), 256u) + 20480u + 6144u + rc +
	    iris_align(256u + 4u * lcus, 256u) + iris_align(256u + (lcus >> 3), 256u) + 98304u + 2816u +
	    iris_align(16u * ((lcumb + 7u) >> 3), 256u) * 2u + iris_align((((lcus << 1) + 7u) & ~7u) * 3u, 256u) +
	    (hevc ? 256u : 0u);
}

/* the line buffers of the encoder and of its scaler (hfi_buffer_line_enc_vpu33) */
static uint32_t
iris_enc_line_size(uint32_t w, uint32_t h, uint32_t lcu, uint32_t hevc)
{
	const uint32_t pipes = IRIS_VPP_PIPES, shift = 256u << (pipes - 1u);
	uint32_t wc = iris_align(w, lcu), hc = iris_align(h, lcu);
	uint32_t ctrl = iris_align(wc, 256u);                        /* the line buffer's control, twice over */
	uint32_t data = iris_align(8u * wc + 1024u, 256u) + iris_align((8u * wc + 1024u) >> 1, 256u) * 2u;
	uint32_t left = hevc ? (hc + 32u) / 32u * 4u * 16u : (hc + 15u) / 16u * 5u * 16u;
	uint32_t recon_left = ((2u * hc + 256u) + shift - 1u) & ~(shift - 1u);
	uint32_t top = hevc ? iris_align(64u * (wc >> 5), 256u) : iris_align(256u + 16u * (wc >> 4), 256u);
	uint32_t metay = iris_align(256u + 64u * (hc / 64u), 256u) * pipes;
	uint32_t metauv = iris_align(256u + 64u * (hc / 32u), 256u) * pipes;
	uint32_t recon = iris_align(2u * wc, 256u);
	uint32_t left_fe = ((((256u + 64u * (hc >> 4)) + shift) - 1u) & ~(shift - 1u)) * pipes;
	uint32_t sde = iris_align(256u + 16u * (wc >> 4), 256u);
	uint32_t sao = iris_align(16u * (wc >> 5), 256u);
	uint32_t most = wc > hc ? wc : hc;
	uint32_t tap_top = ((((most * 2u) + 3u) >> 2) << 4) + 256u;
	uint32_t tap_left = (((8192u + 3u) >> 2) << 5) + 64u;
	uint32_t div_top = (((most + 3u) >> 2) << 4) + 256u;
	uint32_t div_left = ((((most * 2u) + 3u) >> 2) << 5) + 64u;
	uint32_t vpss = iris_align((tap_left + div_left) * 2u * pipes + (tap_top + div_top) * 2u +
	    ((wc + 1u) << 3) + (hc << 3) * pipes, 256u);

	left += 512u;
	left = iris_align(iris_align(left, 512u) * pipes, 256u);
	return ctrl + ctrl + data + left + recon_left + top + metay + metauv + recon + left_fe + sde + sao + vpss;
}

/* the reference pictures' (hfi_buffer_scratch2_enc): four pictures' worth */
static uint32_t
iris_enc_recon_size(uint32_t w, uint32_t h)
{
	uint32_t meta = iris_align(iris_align((w + 31u) / 32u, 64u) * iris_align((h + 7u) / 8u, 16u), 4096u);
	uint32_t size = (iris_align(h, 32u) + iris_align(h >> 1, 32u)) * iris_align(w, 128u) + 2u * meta;

	return size * 4u + 4096u;
}

/* a bitstream buffer of the host (iris_enc_bitstream_buffer_size): the aligned picture's bytes times three, a quarter
 * of that above 720p */
static uint32_t
iris_enc_out_size(uint32_t w, uint32_t h)
{
	uint32_t aw = iris_align(w, 32u), ah = iris_align(h, 32u);
	uint32_t size = aw * ah * 3u;

	if (aw * ah > 4096u * 2176u) {
		size >>= 3;
	} else if (aw * ah > 1280u * 720u) {
		size >>= 2;
	}
	return iris_align(size, 4096u);
}

/* the clock's count in microseconds (the times of a frame's making, said) */
static uint64_t
iris_enc_us(void)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000u;
}

/*
 * The sleep between two looks for what the firmware has to say. (Run 565: a frame's making took 40 to 100 ms by
 * turns where the firmware needs 3, with five of the eight cores idle. The sleep is a timer of the calling thread's,
 * and the kernel puts a timer's waking off by a leeway it picks by the thread's priority band -- tens of milliseconds
 * for a thread of a low one. A leeway of the driver's own, small, has it woken on time: delay_for_interval_with_leeway.)
 */
static void
iris_enc_pause(struct iris_session *s)
{
	const uint64_t began = iris_enc_us();

	if ((s->enc_poll_us & 0x80000000u) != 0) {
		iris_sleep_us(250u);                           /* the calling thread's timers as they are woken */
	} else if (s->enc_poll_us == 0 || s->enc_poll_us > 10000u) {
		delay_for_interval_with_leeway(250u, 50u, NSEC_PER_USEC);
	} else {
		delay_for_interval_with_leeway(s->enc_poll_us, s->enc_poll_us / 4u + 1u, NSEC_PER_USEC);
	}
	/* (run 570: asked for a quarter of a millisecond, such a sleep took 70 to 100 ms by turns from the 169th second of a
	 * run on: the sleeps are counted and timed, that it is known when) */
	s->enc_pauses++;
	s->enc_pause_us += iris_enc_us() - began;
}

static int
iris_enc_alloc_buffers(struct iris_session *s)
{
	const uint32_t hevc = s->codec_type == IRIS_CODEC_HEVC;
	const uint32_t lcu = hevc ? 32u : 16u;
	const uint32_t w = s->width, h = s->height;
	const uint32_t cbr = s->rate_control == 1u;
	const uint32_t stage = cbr ? 1u : 2u;           /* (Linux: two passes, but one where the rate is constant) */
	uint32_t out = iris_enc_out_size(w, h);

	if (out < (1u << 20)) out = 1u << 20;
	s->coded_width = iris_align(w, lcu);
	s->coded_height = iris_align(h, lcu);
	/* the picture as the firmware reads it (iris_yuv_buffer_size_nv12) */
	s->y_stride = iris_align(w, 128u);
	s->y_scanlines = iris_align(h, 32u);
	s->uv_stride = s->y_stride;
	s->uv_scanlines = s->y_scanlines / 2u;
	s->raw_frame_size = iris_align(s->y_stride * s->y_scanlines + s->uv_stride * s->uv_scanlines, 4096u);

	const uint32_t sizes[] = {
		iris_enc_bin_size(w, h, lcu, stage, cbr ? 1u : 0u),
		iris_enc_comv_size(w, h, lcu, hevc),
		iris_enc_non_comv_size(w, h, lcu, hevc),
		iris_enc_line_size(w, h, lcu, hevc),
		iris_enc_recon_size(w, h),
		204800u,                                    /* the ARP (HFI_BUFFER_ARP_ENC) */
	};
	struct iris_dma_buf *bufs[] = { &s->intern_bin, &s->intern_comv, &s->intern_non_comv, &s->intern_line,
	    &s->intern_dpb, &s->intern_arp };
	uint64_t total = 0;

	for (uint32_t i = 0; i < 6u; i++) total += iris_align(sizes[i], (uint32_t)PAGE_SIZE);
	out = iris_align(out, (uint32_t)PAGE_SIZE);
	if (total > IRIS_IOVA_SESSION_STRIDE ||
	    (uint64_t)s->raw_frame_size * IRIS_RAW_POOL_COUNT > IRIS_IOVA_RAW_SESSION_STRIDE ||
	    (uint64_t)out * IRIS_ENC_OUT_COUNT > IRIS_IOVA_BITSTREAM_STRIDE) {
		iris_say("encoder: the session's buffers do not fit their places slot=%u internal=%llu pictures=%u of %u bitstream=%u of %u\n",
		    s->session_id, (unsigned long long)total, IRIS_RAW_POOL_COUNT, s->raw_frame_size, IRIS_ENC_OUT_COUNT, out);
		return EOPNOTSUPP;
	}
	uint32_t slot = s->session_id - 1u;
	uint32_t cur = IRIS_IOVA_INTERNAL + slot * IRIS_IOVA_SESSION_STRIDE;

	for (uint32_t i = 0; i < 6u; i++) {
		if (!iris_dma_alloc_map(bufs[i], cur, sizes[i], false)) return ENOMEM;
		cur += bufs[i]->size;
	}
	cur = IRIS_IOVA_BITSTREAM + slot * IRIS_IOVA_BITSTREAM_STRIDE;
	for (uint32_t i = 0; i < IRIS_ENC_OUT_COUNT; i++) {
		if (!iris_dma_alloc_map(&s->enc_out[i], cur, out, true)) return ENOMEM;
		cur += s->enc_out[i].size;
		s->enc_out_state[i] = IRIS_RAW_HOST;
	}
	cur = IRIS_IOVA_RAW + slot * IRIS_IOVA_RAW_SESSION_STRIDE;
	for (uint32_t i = 0; i < IRIS_RAW_POOL_COUNT; i++) {
		if (!iris_dma_alloc_map(&s->raw[i], cur, s->raw_frame_size, true)) return ENOMEM;
		cur += s->raw[i].size;
		s->raw_state[i] = IRIS_RAW_HOST;
		s->raw_count = i + 1u;
	}
	iris_say("encoder: the buffers slot=%u coded=%ux%u picture=%u (%u x %u, the rows of %u) bitstream=%u of %u; BIN %u,"
	    " COMV %u, NON_COMV %u, LINE %u, the references %u, ARP %u\n", s->session_id, s->coded_width, s->coded_height,
	    s->raw_frame_size, w, h, s->y_stride, IRIS_ENC_OUT_COUNT, s->enc_out[0].size, sizes[0], sizes[1], sizes[2],
	    sizes[3], sizes[4], sizes[5]);
	return 0;
}

/* ---- what the firmware is told ------------------------------------------------------------------------- */

static bool
enc_prop(struct iris_pkt_buf *b, uint32_t type, uint32_t info, uint32_t port, uint32_t value)
{
	return pkt_add_u32(b, type, HFI_HOST_FLAGS_NONE, info, port, value);
}

/*
 * What Linux sends of the encoder's caps with nothing set by a client (inst_fw_cap_milos_enc, each setter's default), at
 * each port's start: `first` is the RAW port's, where what is sent once is.
 */
static bool
iris_enc_caps(struct iris_session *s, struct iris_pkt_buf *b, bool first)
{
	const uint32_t hevc = s->codec_type == IRIS_CODEC_HEVC;
	const uint32_t cbr = s->rate_control == 1u;
	const uint32_t bs = HFI_PORT_BITSTREAM, raw = HFI_PORT_RAW, none = HFI_PORT_NONE;
	uint32_t bitrate = s->bitrate < 160000000u ? s->bitrate : 160000000u;
	bool ok;

	/* H.264 high and the level 5.0, HEVC main and the level 5 (V4L2's numbers, sent as they are); two passes, or one
	 * where the rate is constant; the tablet's two pipes; the sequence header joined with the first frame */
	ok = enc_prop(b, HFI_PROP_PROFILE, HFI_PAYLOAD_U32_ENUM, bs, hevc ? 0u : 4u) &&
	    enc_prop(b, HFI_PROP_LEVEL, HFI_PAYLOAD_U32_ENUM, bs, hevc ? 7u : 14u) &&
	    enc_prop(b, HFI_PROP_STAGE, HFI_PAYLOAD_U32, none, cbr ? 1u : 2u) &&
	    enc_prop(b, HFI_PROP_PIPE, HFI_PAYLOAD_U32, none, IRIS_VPP_PIPES) &&
	    enc_prop(b, HFI_PROP_SEQ_HEADER_MODE, HFI_PAYLOAD_U32_ENUM, bs, 2u) &&
	    enc_prop(b, HFI_PROP_TOTAL_BITRATE, HFI_PAYLOAD_U32, raw, bitrate);
	if (cbr) ok = ok && enc_prop(b, HFI_PROP_TOTAL_PEAK_BITRATE, HFI_PAYLOAD_U32, raw, bitrate);
	ok = ok &&
	    enc_prop(b, HFI_PROP_RATE_CONTROL, HFI_PAYLOAD_U32_ENUM, bs, cbr ? 1u : 0u) &&
	    enc_prop(b, HFI_PROP_MAX_GOP_FRAMES, HFI_PAYLOAD_U32, raw, s->gop) &&
	    enc_prop(b, HFI_PROP_BUFFER_HOST_MAX_COUNT, HFI_PAYLOAD_U32, raw, 64u) &&
	    enc_prop(b, HFI_PROP_BUFFER_HOST_MAX_COUNT, HFI_PAYLOAD_U32, bs, 64u) &&
	    enc_prop(b, HFI_PROP_FLIP, HFI_PAYLOAD_U32_ENUM, raw, 0u) &&
	    enc_prop(b, HFI_PROP_MAX_B_FRAMES, HFI_PAYLOAD_U32, bs, 0u);
	if (!hevc) ok = ok && enc_prop(b, HFI_PROP_CABAC_SESSION, HFI_PAYLOAD_U32, bs, 1u);
	if (first) ok = ok && enc_prop(b, HFI_PROP_IR_RANDOM_PERIOD, HFI_PAYLOAD_U32, bs, 0u);
	return ok;
}

static int iris_enc_wait(struct iris_session *s, uint32_t type, uint32_t port, uint32_t serial, uint32_t ms);

/*
 * A port's start, as Linux's streamon is for the encoder (iris_venc_streamon_input, iris_venc_streamon_output): the port's
 * properties and the caps', the persist buffer (with the first), the port's internal buffers, and START -- its answer
 * waited for here, where Linux reads it with the rest.
 */
static int
iris_enc_start_port(struct iris_session *s, uint32_t port)
{
	struct iris_pkt_buf b;
	const uint32_t bs = HFI_PORT_BITSTREAM;
	bool ok = true;

	pkt_begin(&b, s->wire_session_id);
	if (port == HFI_PORT_RAW) {
		/* the picture: NV12, the whole of it encoded, its rows as they are laid out */
		const uint32_t crop[2] = { 0u, 0u };
		const uint32_t strides[2] = { (s->y_stride << 16) | s->y_scanlines, (s->uv_stride << 16) | s->uv_scanlines };

		ok = enc_prop(&b, HFI_PROP_COLOR_FORMAT, HFI_PAYLOAD_U32_ENUM, port, HFI_COLOR_FMT_NV12) &&
		    enc_prop(&b, HFI_PROP_RAW_RESOLUTION, HFI_PAYLOAD_32_PACKED, port, (s->width << 16) | s->height) &&
		    pkt_add(&b, HFI_PROP_CROP_OFFSETS, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_64_PACKED, port, crop, sizeof(crop)) &&
		    pkt_add(&b, HFI_PROP_LINEAR_STRIDE_SCANLINE, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_64_PACKED, port, strides,
		        sizeof(strides)) &&
		    enc_prop(&b, HFI_PROP_SIGNAL_COLOR_INFO, HFI_PAYLOAD_32_PACKED, port,
		        3u | (2u << 8) | (2u << 16) | (5u << 26));      /* the colour and the format unsaid */
	} else {
		/* the bitstream: the coded size, and what the codec's alignment added below and right of the picture */
		const uint32_t crop[2] = { 0u, ((s->coded_width - s->width) << 16) | (s->coded_height - s->height) };

		ok = enc_prop(&b, HFI_PROP_BITSTREAM_RESOLUTION, HFI_PAYLOAD_32_PACKED, port,
		        (s->coded_width << 16) | s->coded_height) &&
		    pkt_add(&b, HFI_PROP_CROP_OFFSETS, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_64_PACKED, port, crop, sizeof(crop)) &&
		    enc_prop(&b, HFI_PROP_FRAME_RATE, HFI_PAYLOAD_Q16, port, s->frame_rate << 16) &&
		    enc_prop(&b, HFI_PROP_COMV_BUFFER_COUNT, HFI_PAYLOAD_U32, port, IRIS_ENC_OUT_COUNT);
	}
	if (ok) ok = iris_enc_caps(s, &b, port == HFI_PORT_RAW) && iris_cmdq_write(&b);
	if (!ok) return EIO;

	if (port == HFI_PORT_RAW) {
		if (!iris_queue_buffer(s->wire_session_id, HFI_PORT_NONE, HFI_BUFFER_ARP, 0u, s->intern_arp.iova,
		    s->intern_arp.size, 0u, 0)) return EIO;
		iris_say("encoder: the persist buffer given sid=%u bytes=%u\n", s->wire_session_id, s->intern_arp.size);
	} else {
		const struct iris_dma_buf *bufs[] = { &s->intern_comv, &s->intern_bin, &s->intern_non_comv, &s->intern_line,
		    &s->intern_dpb };
		const uint32_t types[] = { HFI_BUFFER_COMV, HFI_BUFFER_BIN, HFI_BUFFER_NON_COMV, HFI_BUFFER_LINE, HFI_BUFFER_DPB };

		for (uint32_t i = 0; i < 5u; i++) {
			if (!iris_queue_buffer(s->wire_session_id, bs, types[i], 0u, bufs[i]->iova, bufs[i]->size, 0u, 0)) return EIO;
			iris_say("encoder: an internal buffer given sid=%u type=%u bytes=%u\n", s->wire_session_id, types[i],
			    bufs[i]->size);
		}
	}
	uint32_t id = 0;

	uint32_t serial = s->enc_reply_serial;

	if (!iris_send_command(s, HFI_CMD_START, port, HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED, 0,
	    &id)) return EIO;
	int error = iris_enc_wait(s, HFI_CMD_START, port, serial, 500u);

	if (error != 0) {
		iris_say("encoder: START on port %u not answered sid=%u id=%u error=%d\n", port, s->wire_session_id, id, error);
		return error;
	}
	s->started_ports |= 1u << port;
	iris_say("encoder: port %u started sid=%u\n", port, s->wire_session_id);
	return 0;
}

/*
 * An answer of the firmware to a command of ours waited for: told by its type and its port, since run 563 showed the
 * answer to STOP (on the bitstream port) coming with the packet id of that port's START. `serial` is how many
 * answers had come when the command was sent; the one waited for is the next of that type on that port. No more
 * than one command of ours is ever unanswered at a time here (a picture in, a frame out).
 */
static int
iris_enc_wait(struct iris_session *s, uint32_t type, uint32_t port, uint32_t serial, uint32_t ms)
{
	for (uint64_t begun = iris_enc_us(), spin_until = begun + (s->enc_spin_us < 2000u ? s->enc_spin_us : 2000u);
	    iris_enc_us() - begun < ms * 1000u;) {
		if (s->error != 0) return s->error;
		int received = iris_receive(s, NULL);

		if (received < 0) return -received;
		if (s->enc_reply_serial > serial) {
			if (s->enc_reply_type == type && s->enc_reply_port == port) return 0;
			iris_say("encoder: an answer to something else came sid=%u type=0x%08x port=%u (waited for 0x%08x on port %u)\n",
			    s->wire_session_id, s->enc_reply_type, s->enc_reply_port, type, port);
			serial = s->enc_reply_serial;
		}
		if (received == 0) {
			if (iris_enc_us() < spin_until) {
				continue;             /* (spun, where that is asked for) */
			}
			iris_enc_pause(s);
		}
	}
	struct hfi_queue_header *qh = iris_qhdr(0u);

	iris_cache_clean_inval(qh, sizeof(*qh));
	iris_say("encoder: no answer sid=%u type=0x%08x port=%u cmdq=%u/%u; DMA retained\n",
	    s->wire_session_id, type, port, qh->read_idx, qh->write_idx);
	return ETIMEDOUT;
}

int
iris_hfi_enc_open(struct iris_session *s)
{
	const uint32_t flags = HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED;
	const uint32_t codec = s->codec_type == IRIS_CODEC_H264 ? HFI_CODEC_ENCODE_AVC : HFI_CODEC_ENCODE_HEVC;
	struct iris_pkt_buf b;
	uint32_t id;
	int error;

	if (g_iris.next_wire_session_id == UINT32_MAX) return EBUSY;
	s->encoder = true;
	s->wire_session_id = ++g_iris.next_wire_session_id;
	iris_say("encoder open begin slot=%u wire=%u codec=%u width=%u height=%u fps=%u bitrate=%u gop=%u rc=%u\n",
	    s->session_id, s->wire_session_id, s->codec_type, s->width, s->height, s->frame_rate, s->bitrate, s->gop,
	    s->rate_control);
	iris_hw_say_clocks("as an encoder's session opens");
	error = iris_enc_alloc_buffers(s);
	if (error != 0) return error;

	/* OPEN addresses the core; the new wire session ID is its U32 payload */
	pkt_begin(&b, 0u);
	id = g_iris.next_packet_id + 1u;
	uint32_t serial = s->enc_reply_serial;

	if (!pkt_add_u32(&b, HFI_CMD_OPEN, flags, HFI_PAYLOAD_U32, HFI_PORT_NONE, s->wire_session_id) ||
	    !iris_cmdq_write(&b)) return EIO;
	error = iris_enc_wait(s, HFI_CMD_OPEN, HFI_PORT_NONE, serial, 500u);
	if (error != 0) {
		iris_say("encoder: OPEN not answered slot=%u wire=%u error=%d\n", s->session_id, s->wire_session_id, error);
		return error;
	}
	s->opened = true;
	pkt_begin(&b, s->wire_session_id);
	if (!pkt_add_u32(&b, HFI_PROP_CODEC, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32_ENUM, HFI_PORT_NONE, codec) ||
	    !iris_cmdq_write(&b)) {
		error = EIO;
		goto failed;
	}
	error = iris_enc_start_port(s, HFI_PORT_RAW);
	if (error == 0) error = iris_enc_start_port(s, HFI_PORT_BITSTREAM);
	if (error != 0) goto failed;
	/* the bitstream buffers, given together: a frame comes back in one of them for each picture */
	for (uint32_t i = 0; i < IRIS_ENC_OUT_COUNT; i++) {
		if (!iris_queue_buffer(s->wire_session_id, HFI_PORT_BITSTREAM, HFI_BUFFER_BITSTREAM, i, s->enc_out[i].iova,
		    s->enc_out[i].size, 0u, 0)) {
			error = EIO;
			goto failed;
		}
		s->enc_out_state[i] = IRIS_RAW_QUEUED;
	}
	iris_say("encoder open done slot=%u wire=%u ports=0x%x bitstream buffers=%u of %u\n", s->session_id,
	    s->wire_session_id, s->started_ports, IRIS_ENC_OUT_COUNT, s->enc_out[0].size);
	return 0;
failed:
	iris_say("encoder open failed slot=%u wire=%u error=%d; the session is to be closed\n", s->session_id,
	    s->wire_session_id, error);
	return error;
}

/* ---- what the firmware answers ------------------------------------------------------------------------- */

/* a buffer the firmware hands back: true to itself, or an error (then the session's) */
static int
iris_enc_return_buffer(struct iris_session *s, const struct hfi_packet *pkt)
{
	const struct iris_dma_buf *buf = NULL;
	uint32_t port = HFI_PORT_BITSTREAM;

	if (pkt->payload_info != HFI_PAYLOAD_STRUCTURE || pkt->size - sizeof(*pkt) < sizeof(struct hfi_buffer)) return EIO;
	const struct hfi_buffer *hb = (const struct hfi_buffer *)((const uint8_t *)pkt + sizeof(*pkt));

	if (hb->addr_offset != 0 || hb->data_offset > hb->buffer_size || hb->data_size > hb->buffer_size - hb->data_offset) {
		return EIO;
	}
	if (hb->type == HFI_BUFFER_RAW) {
		/* a picture consumed: its place is ours again */
		if (pkt->port != HFI_PORT_RAW || hb->index >= s->raw_count || hb->index >= IRIS_RAW_POOL_MAX) return EIO;
		buf = &s->raw[hb->index];
		if (s->raw_state[hb->index] != IRIS_RAW_QUEUED || hb->base_address != buf->iova || hb->buffer_size != buf->size) {
			return EIO;
		}
		s->raw_state[hb->index] = IRIS_RAW_HOST;
		s->input_queued = false;
		s->enc_consumed_us = iris_enc_us();
		return 0;
	}
	if (hb->type == HFI_BUFFER_BITSTREAM) {
		/* a frame: kept where it is until the call takes it out */
		if (pkt->port != HFI_PORT_BITSTREAM || hb->index >= IRIS_ENC_OUT_COUNT) return EIO;
		buf = &s->enc_out[hb->index];
		if (s->enc_out_state[hb->index] != IRIS_RAW_QUEUED || hb->base_address != buf->iova ||
		    hb->buffer_size != buf->size || hb->data_offset != 0) return EIO;
		s->enc_done[hb->index] = *hb;
		s->enc_done[hb->index].reserved[0] = s->enc_picture_type;
		s->enc_out_state[hb->index] = IRIS_RAW_RETURNED;
		if ((hb->flags & HFI_BUF_FW_FLAG_LAST) != 0 && s->draining) s->drain_last = true;
		return 0;
	}
	switch (hb->type) {
	case HFI_BUFFER_BIN: buf = &s->intern_bin; break;
	case HFI_BUFFER_COMV: buf = &s->intern_comv; break;
	case HFI_BUFFER_NON_COMV: buf = &s->intern_non_comv; break;
	case HFI_BUFFER_LINE: buf = &s->intern_line; break;
	case HFI_BUFFER_DPB: buf = &s->intern_dpb; break;          /* the encoder's SCRATCH_2 */
	case HFI_BUFFER_ARP: buf = &s->intern_arp; port = HFI_PORT_NONE; break;
	default: return EIO;
	}
	return pkt->port == port && hb->index == 0u && hb->base_address == buf->iova && hb->buffer_size == buf->size ? 0 : EIO;
}

/*
 * The firmware's messages of an encoder's session, read as the decoder's reader (iris_dispatch_message) reads the
 * decoder's: what it does not know it refuses, so the encoder has its own. The errors of a message are found first; then
 * each packet: a command's answer is SUCCESS or the session's end, a buffer handed back is true to itself, the
 * information packets are noted.
 */
static int
iris_enc_dispatch_message(const uint8_t *msg, uint32_t len, struct iris_session *s,
    struct iris_session *target)
{
	const struct hfi_header *hdr = (const struct hfi_header *)msg;
	bool said = false;

	for (uint32_t off = sizeof(*hdr); off < len; ) {
		const struct hfi_packet *pkt = (const struct hfi_packet *)(msg + off);
		bool system = (pkt->flags & HFI_FW_FLAGS_SYSTEM_ERROR) != 0 ||
		    (pkt->type > HFI_SYSTEM_ERROR_BEGIN && pkt->type < HFI_SYSTEM_ERROR_END);
		bool session = (pkt->flags & HFI_FW_FLAGS_SESSION_ERROR) != 0 ||
		    (pkt->type > HFI_SESSION_ERROR_BEGIN && pkt->type < HFI_SESSION_ERROR_END);

		if (!said && (system || session)) {
			/* every packet of a message the firmware marked */
			said = true;
			for (uint32_t o = sizeof(*hdr); o < len; ) {
				const struct hfi_packet *p = (const struct hfi_packet *)(msg + o);

				iris_say("encoder: in the message sid=%u hdr=%u: type=0x%08x id=%u port=%u flags=0x%x info=%u size=%u\n",
				    hdr->session_id, hdr->header_id, p->type, p->packet_id, p->port, p->flags, p->payload_info,
				    p->size);
				o += p->size;
			}
		}
		if (system) {
			iris_say("encoder: system error sid=%u type=0x%x flags=0x%x\n", hdr->session_id, pkt->type, pkt->flags);
			iris_protocol_fault();
			return EIO;
		}
		if (session) {
			iris_say("encoder: session error sid=%u type=0x%x flags=0x%x\n", hdr->session_id, pkt->type, pkt->flags);
			iris_drain_dbgq();
			s->error = EIO;
			s->fw_session_error = true;
		}
		off += pkt->size;
	}
	if (s->error != 0) return s == target ? s->error : 0;

	s->enc_picture_type = 0;         /* (the type of a picture is said in the message of its frame, where it is said) */
	for (uint32_t off = sizeof(*hdr); off < len; ) {
		const struct hfi_packet *pkt = (const struct hfi_packet *)(msg + off);
		bool buffer = pkt->type == HFI_CMD_BUFFER;
		int error = 0;

		if (s->response_logs < 60u || !buffer) {
			iris_say("encoder: rx sid=%u hdr=%u type=0x%08x id=%u port=%u flags=0x%x info=%u size=%u\n",
			    hdr->session_id, hdr->header_id, pkt->type, pkt->packet_id, pkt->port, pkt->flags, pkt->payload_info,
			    pkt->size);
			s->response_logs++;
		}
		if ((pkt->type & 0xff000000u) == 0x01000000u && !buffer) {
			/* the answer to a command of ours (run 563: to STOP on the bitstream port it comes with the packet id
			 * of that port's START, so answers are told by their type and port). An answer with the information
			 * flag instead of SUCCESS is no refusal: RESUME on the bitstream port after the drain comes so (run 564). */
			if ((pkt->flags & HFI_FW_FLAGS_SUCCESS) == 0 && pkt->type != HFI_CMD_RESUME) {
				iris_say("encoder: not answered SUCCESS sid=%u type=0x%08x port=%u id=%u flags=0x%x\n",
				    hdr->session_id, pkt->type, pkt->port, pkt->packet_id, pkt->flags);
				error = EIO;
			} else {
				if ((pkt->flags & HFI_FW_FLAGS_SUCCESS) == 0) {
					iris_say("encoder: answered with the information flag sid=%u type=0x%08x port=%u flags=0x%x\n",
						hdr->session_id, pkt->type, pkt->port, pkt->flags);
				}
				s->enc_reply_type = pkt->type;
				s->enc_reply_port = pkt->port;
				s->enc_reply_serial++;
			}
		} else if (buffer && !(s->closing && s->fw_session_error)) {
			error = iris_enc_return_buffer(s, pkt);
			if (error != 0 && pkt->payload_info == HFI_PAYLOAD_STRUCTURE &&
			    pkt->size - sizeof(*pkt) >= sizeof(struct hfi_buffer)) {
				const struct hfi_buffer *hb = (const struct hfi_buffer *)((const uint8_t *)pkt + sizeof(*pkt));

				iris_say("encoder: a buffer handed back that is not as expected sid=%u hdr=%u port=%u type=%u index=%u"
				    " base=0x%llx size=%u data_offset=%u data_size=%u flags=0x%x (pictures %u held=%u)\n",
				    hdr->session_id, hdr->header_id, pkt->port, hb->type, hb->index, (unsigned long long)hb->base_address,
				    hb->buffer_size, hb->data_offset, hb->data_size, hb->flags, s->raw_count, s->input_queued);
			}
		} else if (pkt->type == HFI_INFO_BUFFER_OVERFLOW) {
			iris_say("encoder: a frame did not fit its buffer sid=%u port=%u\n", hdr->session_id, pkt->port);
			s->enc_overflow = true;
		} else if (pkt->type == HFI_INFO_HFI_FLAG_DRAIN_LAST) {
			if (s->draining) s->drain_last = true;
		} else if (pkt->type == HFI_PROP_PICTURE_TYPE && (pkt->flags & HFI_FW_FLAGS_INFORMATION) == 0 &&
		    pkt->payload_info == HFI_PAYLOAD_U32 && pkt->size - sizeof(*pkt) >= 4u) {
			s->enc_picture_type = *(const uint32_t *)((const uint8_t *)pkt + sizeof(*pkt));
		}
		if (s->draining && error == 0 && pkt->type == HFI_CMD_DRAIN && pkt->port == HFI_PORT_RAW) {
			s->drain_ack = true;
		}
		if (error != 0) {
			if (s->error == 0) s->error = error;
			break;
		}
		off += pkt->size;
	}
	return s == target ? s->error : 0;
}

/* ---- a picture in, a frame out ------------------------------------------------------------------------- */

/* everything the firmware has said so far read: 0, or the session's error */
static int
iris_enc_read(struct iris_session *s)
{
	for (unsigned i = 0; i < 64u; i++) {
		int received = iris_receive(s, NULL);

		if (received < 0) return -received;
		if (received == 0) break;
	}
	return s->error;
}

/* the frame that came first and is not taken yet: its buffer's place, or IRIS_ENC_OUT_COUNT where none did (a buffer
 * that came back empty is not a frame: it is given again) */
static uint32_t
iris_enc_frame_waiting(struct iris_session *s)
{
	uint32_t got = IRIS_ENC_OUT_COUNT;

	for (uint32_t i = 0; i < IRIS_ENC_OUT_COUNT; i++) {
		if (s->enc_out_state[i] != IRIS_RAW_RETURNED) continue;
		if (s->enc_done[i].data_size == 0) {
			if (!iris_queue_buffer(s->wire_session_id, HFI_PORT_BITSTREAM, HFI_BUFFER_BITSTREAM, i,
			    s->enc_out[i].iova, s->enc_out[i].size, 0u, 0)) {
				s->error = EIO;
				return IRIS_ENC_OUT_COUNT;
			}
			s->enc_out_state[i] = IRIS_RAW_QUEUED;
			continue;
		}
		if (got == IRIS_ENC_OUT_COUNT || s->enc_done[i].timestamp < s->enc_done[got].timestamp) got = i;
		/* (told apart by the pictures' times: the frames come in the pictures' order, so the oldest waiting one is the next) */
	}
	return got;
}

/*
 * The end of the stream, as Linux's is (iris_venc_stop_cmd, iris_venc_start_cmd): DRAIN on the port of the pictures, its
 * answer; what the firmware holds comes out (a frame that comes is left for the call to give); both ports taken again
 * with RESUME. The session is left draining while a frame is still to give: the next call ends the drain.
 */
static int
iris_enc_drain(struct iris_session *s)
{
	const uint32_t flags = HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED;
	uint32_t id = 0;
	int error;

	if (!s->draining) {
		uint32_t serial = s->enc_reply_serial;

		if (!iris_send_command(s, HFI_CMD_DRAIN, HFI_PORT_RAW, flags | HFI_HOST_FLAGS_NON_DISCARDABLE, 0, &id)) return EIO;
		s->draining = true;
		s->drain_ack = false;
		s->drain_last = false;
		s->drain_packet_id = id;
		iris_say("encoder: drain sent sid=%u id=%u\n", s->wire_session_id, id);
		error = iris_enc_wait(s, HFI_CMD_DRAIN, HFI_PORT_RAW, serial, 500u);
		if (error != 0) return error;
	}
	for (uint32_t i = 0; i < 1200u; i++) {
		error = iris_enc_read(s);
		if (error != 0) return error;
		if (iris_enc_frame_waiting(s) != IRIS_ENC_OUT_COUNT) return 0;        /* a frame is still to give */
		if (s->drain_last || (!s->input_queued && i > 200u)) break;
		iris_enc_pause(s);
	}
	if (s->input_queued && !s->drain_last) {
		iris_say("encoder: the drain's end not marked sid=%u (a picture still with the firmware)\n", s->wire_session_id);
		return ETIMEDOUT;
	}
	iris_say("encoder: the drain's end sid=%u last=%u\n", s->wire_session_id, s->drain_last);
	/* both ports taken again, each answer waited for (as the decoder's drain is finished) */
	uint32_t serial = s->enc_reply_serial;

	if (!iris_send_command(s, HFI_CMD_RESUME, HFI_PORT_RAW, flags, HFI_CMD_DRAIN, &id)) return EIO;
	error = iris_enc_wait(s, HFI_CMD_RESUME, HFI_PORT_RAW, serial, 500u);
	if (error != 0) return error;
	serial = s->enc_reply_serial;
	if (!iris_send_command(s, HFI_CMD_RESUME, HFI_PORT_BITSTREAM, flags, HFI_CMD_DRAIN, &id)) return EIO;
	error = iris_enc_wait(s, HFI_CMD_RESUME, HFI_PORT_BITSTREAM, serial, 500u);
	if (error != 0) return error;
	s->draining = false;
	s->drain_ack = false;
	s->drain_last = false;
	iris_say("encoder: drain done sid=%u\n", s->wire_session_id);
	return 0;
}

int
iris_hfi_encode_frame(struct iris_session *s, struct iris_encode_frame *req)
{
	const uint32_t asked = req->flags;
	const bool drain = (asked & IRIS_ENC_DRAIN) != 0;
	const uint32_t w = s->width, h = s->height;
	const uint64_t began = iris_enc_us();
	uint64_t queued = 0, came = 0;
	const uint64_t spin_until = began + s->enc_spin_us;
	int error;

	req->flags = 0;
	req->out_tag = 0;
	req->out_bytes = 0;
	req->out_type = 0;
	if (s->error != 0) return s->error;
	if (s->closing || s->started_ports != ((1u << HFI_PORT_BITSTREAM) | (1u << HFI_PORT_RAW))) return EINVAL;

	if (drain) {
		error = iris_enc_drain(s);
		if (error != 0) return error;
		if (!s->draining) {
			/* the drain is over and nothing came: the stream is at its end */
			req->flags |= IRIS_ENC_DRAINED;
			return 0;
		}
	} else {
		if (s->draining) return EBUSY;
		uint32_t stride = req->in_stride != 0 ? req->in_stride : w;
		uint32_t stride_uv = req->in_stride_uv != 0 ? req->in_stride_uv : stride;     /* (the planes may be laid out differently) */

		if (req->in_user_y == 0 || req->in_user_uv == 0 || req->out_user_addr == 0 || req->out_room == 0 || stride < w ||
		    stride_uv < w) {
			return EINVAL;
		}
		/* a picture's place: one of ours, or one the firmware is done with (waited for, a second at most) */
		uint32_t index = IRIS_RAW_POOL_MAX;

		for (uint32_t i = 0; i < 4000u && index == IRIS_RAW_POOL_MAX; i++) {
			error = iris_enc_read(s);
			if (error != 0) return error;
			for (uint32_t k = 0; k < s->raw_count; k++) {
				if (s->raw_state[k] == IRIS_RAW_HOST) {
					index = k;
					break;
				}
			}
			if (index == IRIS_RAW_POOL_MAX) {
				if (iris_enc_us() < began + s->enc_spin_us) {
					continue;
				}
				iris_enc_pause(s);
			}
		}
		if (index == IRIS_RAW_POOL_MAX) {
			iris_say("encoder: no place for a picture sid=%u (held=%u)\n", s->wire_session_id, s->input_queued);
			return ETIMEDOUT;
		}
		struct iris_dma_buf *rb = &s->raw[index];
		uint8_t *y = (uint8_t *)rb->kva;
		uint8_t *uv = y + (size_t)s->y_stride * s->y_scanlines;
		uint32_t chroma_rows = (h + 1u) / 2u;

		/* the picture copied in, a row at a time, to the firmware's layout */
		for (uint32_t row = 0; row < h; row++) {
			error = copyin((user_addr_t)(req->in_user_y + (uint64_t)row * stride), y + (size_t)row * s->y_stride, w);
			if (error != 0) return error;
		}
		for (uint32_t row = 0; row < chroma_rows; row++) {
			error = copyin((user_addr_t)(req->in_user_uv + (uint64_t)row * stride_uv), uv + (size_t)row * s->uv_stride, w);
			if (error != 0) return error;
		}
		iris_cache_clean_inval((const void *)rb->kva, rb->size);
		struct iris_pkt_buf b;

		if ((asked & IRIS_ENC_KEY_FRAME) != 0) {
		/* in a message of its own, as Linux sends it: with the picture's buffer in the same message the firmware
		 * took neither (run 564) */
		pkt_begin(&b, s->wire_session_id);
		if (!enc_prop(&b, HFI_PROP_REQUEST_SYNC_FRAME, HFI_PAYLOAD_U32_ENUM, HFI_PORT_RAW, 1u) || !iris_cmdq_write(&b)) {
			return EIO;
		}
		}
		/* the picture's time for the firmware (its rate control reads the pictures' times), and its tag kept for the frame's
		 * coming back: the frames come in the order of the pictures (no B pictures) */
		uint64_t when = req->in_time_us != 0 ? req->in_time_us :
		    (uint64_t)s->enc_frames_in * 1000000u / (s->frame_rate != 0 ? s->frame_rate : 30u);

		s->enc_tags[s->enc_frames_in % 16u] = req->in_tag;
		s->enc_consumed_us = 0;
		if (!iris_queue_buffer_ts(s->wire_session_id, HFI_PORT_RAW, HFI_BUFFER_RAW, index, rb->iova, rb->size,
		    s->raw_frame_size, when, 0)) return EIO;
		queued = iris_enc_us();
		s->raw_state[index] = IRIS_RAW_QUEUED;
		s->input_queued = true;
		s->enc_frames_in++;
		if (s->enc_frames_in <= 4u || (s->enc_frames_in % 30u) == 0) {
			iris_say("encoder: picture given sid=%u number=%u place=%u bytes=%u tag=%llu key=%u\n", s->wire_session_id,
			    s->enc_frames_in, index, s->raw_frame_size, (unsigned long long)req->in_tag,
			    (asked & IRIS_ENC_KEY_FRAME) != 0);
		}
	}

	/* the frame: waited for, a second at most */
	uint32_t got = IRIS_ENC_OUT_COUNT;

	while (got == IRIS_ENC_OUT_COUNT && iris_enc_us() - queued < 1000000u) {
		error = iris_enc_read(s);
		if (error != 0) return error;
		got = iris_enc_frame_waiting(s);
		if (got == IRIS_ENC_OUT_COUNT) {
			if (s->error != 0) return s->error;
			if (iris_enc_us() < spin_until) continue;      /* (spun, where that is asked for) */
			iris_enc_pause(s);
		}
	}
	if (got == IRIS_ENC_OUT_COUNT) {
		iris_say("encoder: no frame came sid=%u (pictures %u given, held=%u)\n", s->wire_session_id, s->enc_frames_in,
		    s->input_queued);
		return ETIMEDOUT;
	}
	came = iris_enc_us();
	struct iris_dma_buf *ob = &s->enc_out[got];
	const struct hfi_buffer *hb = &s->enc_done[got];
	uint32_t bytes = hb->data_size < req->out_room ? hb->data_size : req->out_room;

	iris_cache_clean_inval((const void *)ob->kva, ob->size);
	error = copyout((const void *)(ob->kva + hb->data_offset), (user_addr_t)req->out_user_addr, bytes);
	if (error != 0) return error;
	req->out_bytes = hb->data_size;
	req->out_tag = s->enc_tags[s->enc_frames_out++ % 16u];
	req->out_type = hb->reserved[0];
	if ((hb->reserved[0] & 0x39u) != 0) req->flags |= IRIS_ENC_IS_KEY_FRAME;   /* IDR, I, CRA, BLA */
	if (s->enc_overflow) req->flags |= IRIS_ENC_OVERFLOW;
	if (!iris_queue_buffer(s->wire_session_id, HFI_PORT_BITSTREAM, HFI_BUFFER_BITSTREAM, got, ob->iova, ob->size, 0u, 0)) {
		return EIO;
	}
	s->enc_out_state[got] = IRIS_RAW_QUEUED;
	s->enc_bytes_out += hb->data_size;
	/* (the times of the making: the picture in, the firmware, the frame out -- said of the first frames and of every slow
	 * one, that a delay is told for whose it is) */
	uint64_t ended = iris_enc_us();
	if (s->enc_frames_in <= 4u || (s->enc_frames_in % 30u) == 0 || ended - began > 20000u || (s->enc_poll_us & 0x40000000u) != 0) {
		iris_say("encoder: frame sid=%u number=%u place=%u bytes=%u type=%u flags=0x%x tag=%llu; %u pictures, %u bytes;\n",
		    s->wire_session_id, s->enc_frames_in, got, hb->data_size, hb->reserved[0], hb->flags,
		    (unsigned long long)hb->timestamp, s->enc_frames_in, s->enc_bytes_out);
		iris_say("encoder:   its making: the picture given in %llu us, the firmware took %llu, the frame taken out in %llu\n",
		    (unsigned long long)(queued - began), (unsigned long long)(came - queued), (unsigned long long)(ended - came));
		/* the sleeps said */
		iris_say("encoder:   the firmware took the picture back %llu us after it was given, the frame %llu; %u sleeps for %llu us in all\n",
		    (unsigned long long)(s->enc_consumed_us != 0 ? s->enc_consumed_us - queued : 0), (unsigned long long)(came - queued),
		    s->enc_pauses, (unsigned long long)s->enc_pause_us);
		s->enc_pauses = 0;
		s->enc_pause_us = 0;
	if (came - queued > 20000u && s->enc_slow_said < 3u) {
		s->enc_slow_said++;
		iris_hw_say_clocks("as a frame is slow");
	}
	}
	return 0;
}
