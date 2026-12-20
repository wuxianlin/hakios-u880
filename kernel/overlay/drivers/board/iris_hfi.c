/*
 * HFI Gen2 protocol & session engine for the decoder (the reference port's, where it was seen working on a VPU 3.5; the
 * tablet's is a VPU 3.3 with two pipes: IRIS_VPP_PIPES, iris_private.h).  Its registers are read and written through
 * iris_private.h's mmio_r32() and mmio_w32().  The encoder (2026-12-13) is iris_enc.inc's, included below the message
 * reader: the same queues and packets, its messages read by its own reader.
 */
#include "iris_private.h"

static inline uint32_t
iris_align(uint32_t v, uint32_t a)
{
	return (v + a - 1u) & ~(a - 1u);
}

static struct hfi_queue_header *
iris_qhdr(uint32_t idx)
{
	return (struct hfi_queue_header *)(g_iris.uc_region.kva + 0x120u + idx * sizeof(struct hfi_queue_header));
}

static uint32_t *
iris_qring(uint32_t off)
{
	return (uint32_t *)(g_iris.uc_region.kva + off);
}

/* hakios_say has a 400-byte line buffer; split firmware text without truncating it. */
static void
iris_diag_text(const char *kind, const char *text, uint32_t capacity)
{
	uint32_t length = (uint32_t)strnlen(text, capacity);
	for (uint32_t off = 0; off < length; ) {
		uint32_t count = length - off;
		if (count > 240u) count = 240u;
		iris_say("VPU %s +%u: %.*s\n", kind, off, (int)count, text + off);
		off += count;
	}
	if (length == capacity) iris_say("VPU %s: no terminator in %u bytes\n", kind, capacity);
}

static void
iris_dump_sfr(void)
{
	if (g_iris.sfr_region.kva == 0 || g_iris.sfr_region.size < 4u) return;
	uint32_t capacity = g_iris.sfr_region.size;
	if (capacity > IRIS_IOVA_SFR_SIZE) capacity = IRIS_IOVA_SFR_SIZE;
	iris_cache_clean_inval((const void *)g_iris.sfr_region.kva, capacity);
	const uint32_t *sfr = (const uint32_t *)g_iris.sfr_region.kva;
	uint32_t size = sfr[0];
	if (size <= 4u || size > capacity) {
		iris_say("VPU SFR: invalid size=%u capacity=%u\n", size, capacity);
		return;
	}
	iris_diag_text("SFR", (const char *)(sfr + 1), size - 4u);
}

static void
iris_drain_dbgq(void)
{
	/* iris_lock serializes the scratch buffer; keep 4 KiB off nested HFI receive stacks. */
	static uint32_t packet[1024];
	iris_dump_sfr();
	if (g_iris.uc_region.kva == 0 ||
	    g_iris.uc_region.size < IRIS_HFI_DBGQ_OFF + IRIS_HFI_Q_BYTES) return;
	struct hfi_queue_header *qh = iris_qhdr(2u);
	uint32_t *ring = iris_qring(IRIS_HFI_DBGQ_OFF);
	iris_cache_clean_inval(qh, sizeof(*qh));
	uint32_t rd = qh->read_idx, wr = qh->write_idx;
	if (rd >= IRIS_HFI_Q_DWORDS || wr >= IRIS_HFI_Q_DWORDS) {
		iris_say("VPU debug: invalid indices rd=%u wr=%u\n", rd, wr);
		return;
	}
	/* Freeze the producer limit; at most 16 complete records (under 64 KiB) per call. */
	uint32_t avail = wr >= rd ? wr - rd : IRIS_HFI_Q_DWORDS - rd + wr;
	for (uint32_t records = 0; avail != 0 && records < 16u; records++) {
		iris_cache_clean_inval(&ring[rd], sizeof(uint32_t));
		uint32_t bytes = ring[rd];
		/* Native __flush_debug_queue accepts 16..4095 bytes; __read_queue uses words. */
		if (bytes < 16u || bytes >= sizeof(packet) || (bytes & 3u) != 0) {
			iris_say("VPU debug: invalid length=%u rd=%u wr=%u\n", bytes, rd, wr);
			return;
		}
		uint32_t words = bytes / 4u;
		if (words > avail) {
			iris_say("VPU debug: incomplete length=%u available=%u rd=%u wr=%u\n",
			    bytes, avail * 4u, rd, wr);
			return;
		}
		uint32_t first = IRIS_HFI_Q_DWORDS - rd;
		if (first > words) first = words;
		iris_cache_clean_inval(&ring[rd], first * 4u);
		memcpy(packet, &ring[rd], first * 4u);
		if (words > first) {
			iris_cache_clean_inval(ring, (words - first) * 4u);
			memcpy((uint8_t *)packet + first * 4u, ring, (words - first) * 4u);
		}
		/* Firmware may reuse consumed words as soon as read_idx is published. */
		uint32_t start = rd;
		rd = (rd + words) % IRIS_HFI_Q_DWORDS;
		avail -= words;
		qh->read_idx = rd;
		iris_cache_clean_inval(qh, sizeof(*qh));
		iris_say("VPU debug: rd=%u bytes=%u type=0x%x\n", start, bytes, packet[1]);
		/* Native text starts at byte 0x11, after the 16-byte header and marker. */
		if (bytes > 17u) iris_diag_text("debug", (const char *)packet + 17u, bytes - 17u);
	}
	if (avail != 0) iris_say("VPU debug: deferred words=%u rd=%u wr=%u\n", avail, rd, wr);
}

/* ---- Packet Builder & Queue Ring I/O --------------------------------------------------------- */

struct iris_pkt_buf {
	uint8_t  bytes[1024];
	uint32_t used;
};

static void
pkt_begin(struct iris_pkt_buf *b, uint32_t session_id)
{
	memset(b, 0, sizeof(*b));
	struct hfi_header *hdr = (struct hfi_header *)b->bytes;
	hdr->size = sizeof(struct hfi_header);
	hdr->session_id = session_id;
	hdr->header_id = ++g_iris.next_header_id;
	hdr->num_packets = 0;
	b->used = sizeof(struct hfi_header);
}

static bool
pkt_add(struct iris_pkt_buf *b, uint32_t type, uint32_t flags, uint32_t info,
    uint32_t port, const void *payload, uint32_t payload_bytes)
{
	uint32_t aligned_payload = iris_align(payload_bytes, 4u);
	uint32_t pkt_sz = (uint32_t)sizeof(struct hfi_packet) + aligned_payload;
	if (b->used + pkt_sz > sizeof(b->bytes)) {
		return false;
	}
	struct hfi_packet *p = (struct hfi_packet *)(b->bytes + b->used);
	p->size = pkt_sz;
	p->type = type;
	p->flags = flags;
	p->payload_info = info;
	p->port = port;
	p->packet_id = ++g_iris.next_packet_id;
	if (payload != NULL && payload_bytes > 0) {
		memcpy(b->bytes + b->used + sizeof(struct hfi_packet), payload, payload_bytes);
	}
	b->used += pkt_sz;
	struct hfi_header *hdr = (struct hfi_header *)b->bytes;
	hdr->size = b->used;
	hdr->num_packets++;
	return true;
}

static bool
pkt_add_u32(struct iris_pkt_buf *b, uint32_t type, uint32_t flags, uint32_t info,
    uint32_t port, uint32_t val)
{
	return pkt_add(b, type, flags, info, port, &val, sizeof(val));
}

static bool
iris_cmdq_write(const struct iris_pkt_buf *b)
{
	struct hfi_queue_header *qh = iris_qhdr(0u);
	uint32_t *ring = iris_qring(IRIS_HFI_CMDQ_OFF);
	uint32_t dwords = b->used / 4u;
	const uint32_t *src = (const uint32_t *)b->bytes;

	iris_cache_clean_inval(qh, sizeof(*qh));
	uint32_t rd = qh->read_idx;
	uint32_t wr = qh->write_idx;
	if (rd >= IRIS_HFI_Q_DWORDS || wr >= IRIS_HFI_Q_DWORDS) {
		return false;
	}
	uint32_t free_dw = (rd > wr) ? (rd - wr - 1u) : (IRIS_HFI_Q_DWORDS - (wr - rd) - 1u);
	if (dwords == 0 || dwords > free_dw) {
		return false;
	}

	uint32_t first = IRIS_HFI_Q_DWORDS - wr;
	if (first > dwords) {
		first = dwords;
	}
	memcpy(&ring[wr], src, first * 4u);
	iris_cache_clean_inval(&ring[wr], first * 4u);
	if (dwords > first) {
		memcpy(&ring[0], src + first, (dwords - first) * 4u);
		iris_cache_clean_inval(&ring[0], (dwords - first) * 4u);
	}

	qh->write_idx = (wr + dwords) % IRIS_HFI_Q_DWORDS;
	iris_cache_clean_inval(qh, sizeof(*qh));
	mmio_w32(g_iris.mmio, VPU_CPU_IC_SOFTINT, 1u);
	const struct hfi_header *hdr = (const struct hfi_header *)b->bytes;
	for (uint32_t off = sizeof(*hdr); off < b->used; ) {
		const struct hfi_packet *p = (const struct hfi_packet *)(b->bytes + off);
		if (p->type != HFI_CMD_BUFFER) {
			iris_say("tx sid=%u hdr=%u type=0x%08x id=%u port=%u flags=0x%x info=%u cmdq=%u/%u\n",
			    hdr->session_id, hdr->header_id, p->type, p->packet_id, p->port,
			    p->flags, p->payload_info, rd, qh->write_idx);
		}
		off += p->size;
	}
	return true;
}

/* A packet on its own, under a header of its own, written at once: how Linux's iris driver gives the firmware a session's packets
 * (iris_hfi_gen2_session_set_property(): iris_hfi_gen2_create_header(), iris_hfi_gen2_create_packet(), then
 * iris_hfi_queue_cmd_write() for the one), and how the stock driver's does. A header of many packets is what Linux's gives the
 * firmware for the core's own initialization only (iris_hfi_gen2_packet_sys_init()), and that is what this driver's is too. Until
 * 2026-12-19 this driver put a session's properties, and a port's subscriptions with its start, under one header of many packets
 * (the firmware took them so for H.264, HEVC and VP9). */
static bool
pkt_send(uint32_t session_id, uint32_t type, uint32_t flags, uint32_t info,
    uint32_t port, const void *payload, uint32_t payload_bytes)
{
	struct iris_pkt_buf b;

	pkt_begin(&b, session_id);
	return pkt_add(&b, type, flags, info, port, payload, payload_bytes) && iris_cmdq_write(&b);
}

static bool
pkt_send_u32(uint32_t session_id, uint32_t type, uint32_t flags, uint32_t info,
    uint32_t port, uint32_t val)
{
	return pkt_send(session_id, type, flags, info, port, &val, sizeof(val));
}

static uint32_t
iris_msgq_read_one(uint8_t *dst, uint32_t dst_cap)
{
	struct hfi_queue_header *qh = iris_qhdr(1u);
	uint32_t *ring = iris_qring(IRIS_HFI_MSGQ_OFF);

	uint32_t intr = mmio_r32(g_iris.mmio, VPU_WRAPPER_INTR_STATUS);
	if (intr != 0) {
		mmio_w32(g_iris.mmio, VPU_CPU_CS_A2HSOFTINTCLR, 1u);
	}

	iris_cache_clean_inval(qh, sizeof(*qh));
	uint32_t rd = qh->read_idx;
	uint32_t wr = qh->write_idx;
	if (rd == wr || rd >= IRIS_HFI_Q_DWORDS || wr >= IRIS_HFI_Q_DWORDS) {
		return 0;
	}

	iris_cache_clean_inval(&ring[rd], 64u);
	uint32_t byte_len = ring[rd];
	uint32_t dwords = iris_align(byte_len, 4u) / 4u;
	uint32_t avail = (wr >= rd) ? (wr - rd) : (IRIS_HFI_Q_DWORDS - rd + wr);
	if (byte_len < sizeof(struct hfi_header) || dwords > avail || dwords * 4u > dst_cap) {
		qh->read_idx = wr;
		iris_cache_clean_inval(qh, sizeof(*qh));
		return 0;
	}

	uint32_t first = IRIS_HFI_Q_DWORDS - rd;
	if (first > dwords) {
		first = dwords;
	}
	iris_cache_clean_inval(&ring[rd], first * 4u);
	memcpy(dst, &ring[rd], first * 4u);
	if (dwords > first) {
		iris_cache_clean_inval(&ring[0], (dwords - first) * 4u);
		memcpy(dst + first * 4u, &ring[0], (dwords - first) * 4u);
	}
	qh->read_idx = (rd + dwords) % IRIS_HFI_Q_DWORDS;
	iris_cache_clean_inval(qh, sizeof(*qh));
	return dwords * 4u;
}

/* ---- System Init & Buffer Sizing ------------------------------------------------------------- */

static bool
iris_validate_message(const uint8_t *msg, uint32_t len)
{
	if (len < sizeof(struct hfi_header) + sizeof(struct hfi_packet) || (len & 3u) != 0) {
		return false;
	}
	const struct hfi_header *hdr = (const struct hfi_header *)msg;
	if (hdr->size != len || hdr->num_packets == 0) {
		return false;
	}
	uint32_t off = sizeof(*hdr);
	for (uint32_t i = 0; i < hdr->num_packets; i++) {
		if (off > len || len - off < sizeof(struct hfi_packet)) {
			return false;
		}
		const struct hfi_packet *pkt = (const struct hfi_packet *)(msg + off);
		if (pkt->size < sizeof(*pkt) || pkt->size > len - off || (pkt->size & 3u) != 0) {
			return false;
		}
		uint32_t need = 0;
		switch (pkt->payload_info) {
		case HFI_PAYLOAD_U32:
		case HFI_PAYLOAD_U32_ENUM:
		case HFI_PAYLOAD_32_PACKED:
		case HFI_PAYLOAD_U32_ARRAY: need = 4u; break;
		case HFI_PAYLOAD_U64:
		case HFI_PAYLOAD_64_PACKED: need = 8u; break;
		case HFI_PAYLOAD_STRUCTURE:
			if (pkt->type == HFI_CMD_BUFFER) need = sizeof(struct hfi_buffer);
			break;
		default: break;
		}
		if (need > pkt->size - sizeof(*pkt)) {
			return false;
		}
		off += pkt->size;
	}
	return off == len;
}

bool
iris_hfi_sys_init(void)
{
	struct iris_pkt_buf b;
	const uint32_t cmd_flags = HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED | HFI_HOST_FLAGS_NON_DISCARDABLE;
	const uint32_t prop_flags = HFI_HOST_FLAGS_NONE;

	pkt_begin(&b, 0);
	pkt_add_u32(&b, HFI_CMD_INIT, cmd_flags, HFI_PAYLOAD_U32, HFI_PORT_NONE, 1u);
	/* UBWC packets have separate IDs; the core reply must match INIT. */
	uint32_t init_packet_id = g_iris.next_packet_id;
	pkt_add_u32(&b, HFI_PROP_UBWC_MAX_CHANNELS, prop_flags, HFI_PAYLOAD_U32, HFI_PORT_NONE, 8u);
	pkt_add_u32(&b, HFI_PROP_UBWC_MAL_LENGTH, prop_flags, HFI_PAYLOAD_U32, HFI_PORT_NONE, 32u);
	pkt_add_u32(&b, HFI_PROP_UBWC_HBB, prop_flags, HFI_PAYLOAD_U32, HFI_PORT_NONE, 16u);
	pkt_add_u32(&b, HFI_PROP_UBWC_BANK_SWZL_LEVEL1, prop_flags, HFI_PAYLOAD_U32, HFI_PORT_NONE, 0u);
	pkt_add_u32(&b, HFI_PROP_UBWC_BANK_SWZL_LEVEL2, prop_flags, HFI_PAYLOAD_U32, HFI_PORT_NONE, 1u);
	pkt_add_u32(&b, HFI_PROP_UBWC_BANK_SWZL_LEVEL3, prop_flags, HFI_PAYLOAD_U32, HFI_PORT_NONE, 1u);
	pkt_add_u32(&b, HFI_PROP_UBWC_BANK_SPREADING, prop_flags, HFI_PAYLOAD_U32, HFI_PORT_NONE, 1u);

	if (!iris_cmdq_write(&b)) {
		return false;
	}
	iris_say("HFI INIT wait id=%u\n", init_packet_id);

	uint8_t msg[2048];
	/* (the reference port waited a quarter of a second; Linux gives the firmware up to a second for its first answer:
	 * iris_wait_for_system_response() -- two seconds here) */
	for (uint32_t i = 0; i < 8000u; i++) {
		uint32_t len = iris_msgq_read_one(msg, sizeof(msg));
		if (len >= sizeof(struct hfi_header)) {
			const struct hfi_header *hdr = (const struct hfi_header *)msg;
			if (!iris_validate_message(msg, len)) {
				iris_say("HFI INIT invalid header size=%u len=%u\n", hdr->size, len);
				return false;
			}
			bool init_done = false;
			uint32_t off = sizeof(struct hfi_header);
			for (uint32_t p = 0; p < hdr->num_packets; p++) {
				const struct hfi_packet *pkt = (const struct hfi_packet *)(msg + off);
				if ((pkt->flags & HFI_FW_FLAGS_SYSTEM_ERROR) != 0 ||
				    (pkt->type > HFI_SYSTEM_ERROR_BEGIN && pkt->type < HFI_SYSTEM_ERROR_END)) {
					iris_say("HFI INIT system error type=0x%08x flags=0x%08x\n", pkt->type, pkt->flags);
					iris_drain_dbgq();
					return false;
				}
				if ((pkt->flags & HFI_FW_FLAGS_SESSION_ERROR) != 0 ||
				    (pkt->type > HFI_SESSION_ERROR_BEGIN && pkt->type < HFI_SESSION_ERROR_END)) {
					iris_say("HFI INIT session error type=0x%08x flags=0x%08x\n", pkt->type, pkt->flags);
					iris_drain_dbgq();
					return false;
				}
				if (pkt->type == HFI_CMD_INIT) {
					iris_say("HFI INIT reply session=%u id=%u flags=0x%08x expected=%u\n",
					    hdr->session_id, pkt->packet_id, pkt->flags, init_packet_id);
				}
				if (hdr->session_id == 0u && pkt->type == HFI_CMD_INIT &&
				    pkt->packet_id == init_packet_id && (pkt->flags & HFI_FW_FLAGS_SUCCESS) != 0) {
					init_done = true;
				}
				off += pkt->size;
			}
			/* A later packet in the same reply can report a system error. */
			if (init_done) {
				iris_say("HFI INIT done id=%u\n", init_packet_id);
				return true;
			}
		}
		iris_sleep_us(250);
	}
	iris_drain_dbgq();
	uint32_t cb_off = (g_iris.smmu_pages + g_iris.smmu_cb) * g_iris.smmu_page;
	uint32_t fsr = mmio_r32(g_iris.smmu, cb_off + IRIS_CB_FSR);
	iris_say("HFI INIT timeout id=%u fsr=0x%08x\n", init_packet_id, fsr);
	return false;
}

static bool
iris_queue_buffer_ts(uint32_t session_id, uint32_t port, uint32_t buf_type, uint32_t idx,
    uint64_t iova, uint32_t buf_size, uint32_t data_size, uint64_t timestamp, uint32_t buf_flags)
{
	struct iris_pkt_buf pkt;
	struct hfi_buffer hb;

	memset(&hb, 0, sizeof(hb));
	hb.type = buf_type;
	hb.index = idx;
	hb.base_address = iova;
	hb.buffer_size = buf_size;
	hb.data_size = data_size;
	hb.timestamp = timestamp;
	hb.flags = buf_flags | HFI_BUF_HOST_FLAGS_CB_NON_SECURE;

	pkt_begin(&pkt, session_id);
	uint32_t flags = HFI_HOST_FLAGS_INTR_REQUIRED;
	if ((buf_flags & HFI_BUF_HOST_FLAG_RELEASE) != 0) flags |= HFI_HOST_FLAGS_RESPONSE_REQUIRED;
	return pkt_add(&pkt, HFI_CMD_BUFFER, flags, HFI_PAYLOAD_STRUCTURE,
	    port, &hb, sizeof(hb)) && iris_cmdq_write(&pkt);
}

static bool
iris_queue_buffer(uint32_t session_id, uint32_t port, uint32_t buf_type, uint32_t idx,
    uint64_t iova, uint32_t buf_size, uint32_t data_size, uint32_t buf_flags)
{
	return iris_queue_buffer_ts(session_id, port, buf_type, idx, iova, buf_size, data_size, 0, buf_flags);
}

static bool
iris_free_session_buffers(struct iris_session *s)
{
	struct iris_dma_buf *bufs[] = { &s->bitstream, &s->intern_bin, &s->intern_comv,
		&s->intern_non_comv, &s->intern_line, &s->intern_persist, &s->intern_partial, &s->intern_dpb, &s->psc_comv, &s->intern_arp };
	bool freed = true;
	for (uint32_t i = 0; i < sizeof(bufs) / sizeof(bufs[0]); i++) {
		if (!iris_dma_free_unmap(bufs[i])) freed = false;
	}
	for (uint32_t i = 0; i < IRIS_ENC_OUT_COUNT; i++) {
		if (!iris_dma_free_unmap(&s->enc_out[i])) freed = false;
		else s->enc_out_state[i] = IRIS_RAW_HOST;
	}
	for (uint32_t i = 0; i < IRIS_RAW_POOL_MAX; i++) {
		if (iris_dma_free_unmap(&s->raw[i])) s->raw_state[i] = IRIS_RAW_HOST;
		else freed = false;
	}
	return freed;
}

/*
 * (2026-12-18, the Alldocube U880) The sessions of a firmware that answered a system error are let go here: their STOP and
 * CLOSE are not to be had, and iris_hfi_session_close() keeps their DMA for it. The decoder is put away and brought up again
 * for what comes next (iris_hw_revive()), and the context the dead firmware's is gone with it: so the kernel memory of their
 * buffers is freed without a word to the SMMU, and the slots are given back. How many there were.
 */
uint32_t
iris_abandon_dead_sessions(void)
{
	struct iris_dma_buf *bufs[10 + IRIS_ENC_OUT_COUNT + IRIS_RAW_POOL_MAX];
	uint32_t let = 0;

	for (uint32_t i = 0; i < IRIS_MAX_SESSIONS; i++) {
		struct iris_session *s = &g_iris.sessions[i];

		if (!s->active) continue;
		let++;
		memset(bufs, 0, sizeof(bufs));
		bufs[0] = &s->bitstream;
		bufs[1] = &s->intern_bin;
		bufs[2] = &s->intern_comv;
		bufs[3] = &s->intern_non_comv;
		bufs[4] = &s->intern_line;
		bufs[5] = &s->intern_persist;
		bufs[6] = &s->intern_partial;
		bufs[7] = &s->intern_dpb;
		bufs[8] = &s->psc_comv;
		bufs[9] = &s->intern_arp;
		for (uint32_t j = 0; j < IRIS_ENC_OUT_COUNT; j++) bufs[10 + j] = &s->enc_out[j];
		for (uint32_t j = 0; j < IRIS_RAW_POOL_MAX; j++) bufs[10 + IRIS_ENC_OUT_COUNT + j] = &s->raw[j];
		for (uint32_t j = 0; j < sizeof(bufs) / sizeof(bufs[0]); j++) {
			struct iris_dma_buf *buf = bufs[j];

			if (buf->kva != 0 && buf->size != 0) {
				kmem_free(kernel_map, buf->kva, buf->size);
			}
			memset(buf, 0, sizeof(*buf));
		}
		iris_say("the firmware's error: session %u (wire %u) let go\n", s->session_id, s->wire_session_id);
		memset(s, 0, sizeof(*s));
	}
	return let;
}

static uint32_t
iris_qc08c_size(const struct iris_session *s)
{
	uint32_t w = s->y_stride, h = s->y_scanlines;
	uint32_t y = iris_align(w * h, 4096u);
	uint32_t uv = iris_align(w * iris_align(h / 2u, 32u), 4096u);
	uint32_t ym = iris_align(iris_align((w + 31u) / 32u, 64u) *
	    iris_align((h + 7u) / 8u, 16u), 4096u);
	uint32_t uvm = iris_align(iris_align((w / 2u + 15u) / 16u, 64u) *
	    iris_align((h / 2u + 7u) / 8u, 16u), 4096u);
	return iris_align(y + uv + ym + uvm, 4096u);
}

static uint32_t iris_comv_size(const struct iris_session *s, uint32_t w, uint32_t h, uint32_t count);

/*
 * The session's property set, by boot-args read once (iris_session_args()): the reference port's, as it is -- or with
 * what Linux sends before the first START besides (drivers/media/platform/qcom/iris: iris_set_properties(),
 * iris_hfi_gen2_session_start()), each by a bit, that the runs can try them one at a time.
 *   iris_props=N    a bit for each of Linux's that is sent too: 1 PIPE (the tablet's two); 2 BUFFER_HOST_MAX_COUNT (64);
 *                   4 DEC_START_FROM_RAP_FRAME (1); 8 the stream's CROP_OFFSETS (none), LUMA_CHROMA_BIT_DEPTH (8 bit),
 *                   CODED_FRAMES (progressive), BUFFER_FW_MIN_OUTPUT_COUNT (4) and PIC_ORDER_CNT_TYPE (0) before the
 *                   buffers; 16 PROFILE and LEVEL (H.264 high and 6.1, HEVC main and 6.1: Linux's defaults, in its
 *                   numbering); 32 SIGNAL_COLOR_INFO (nothing said of the colour); 64 without DECODE_ORDER_OUTPUT
 *                   (Linux never sends it: the pictures come in their display order, five held back -- not for the
 *                   system's player: below; iris_props=64; the default of the morning of 2026-12-10, patch-12)
 *   iris_stage=N     the stage: 0 (the default) 1 always, the reference port's finding; 1 Linux's rule (iris_set_stage()):
 *                   1 below 1280 x 720, 2 from there
 *   iris_comv=N      the count of COMV buffers the firmware is told of (HFI_PROP_COMV_BUFFER_COUNT) and the buffer is
 *                   sized for: 8 (the default), the reference port's; Linux tells 4 at the first START and what the
 *                   firmware's first PSC asks for after it
 *   iris_trace=1     every buffer the firmware hands back on the picture's port is said, with what it is (a picture
 *                   lost on the way is looked for with it)
 */
/*
 * What iris_props is without a boot-arg: the reference port's set, DECODE_ORDER_OUTPUT among it (0) -- the pictures
 * come out as they are decoded, each in the decode call that gave it.
 *
 * With the display order (64: patch-iris-u880-12.py made it the default in the morning of 2026-12-10; the firmware
 * gives the pictures in it only without DECODE_ORDER_OUTPUT -- run 375's trace against run 373's) the firmware holds
 * each picture five back, and the system's player cannot take that (VideoToolbox with FigVideoDecoder in
 * mediaplaybackd, Safari's film, runs 396 to 401): the first decode call answers NEED_MORE, VideoToolbox at once asks
 * for the delayed frames, the plug-in drains the firmware and the firmware lets its references go -- the second picture
 * is data-corrupt and the GOP is lost, by a race the first picture itself; and every picture is five calls late: the
 * player's own measure of a decode 0.19 s a picture (400), 1.3 s (401), for a film of 33 ms a picture. In the decode
 * order the picture comes out in its call: the player's decode 0.029 s, 115 pictures and none dropped (399, 403), the
 * images queue shows consecutive pictures on the glass 16.7 ms each (it shows each at its own time: the order they
 * arrive in is its to sort), and ioshot has the film itself on the glass (403).
 */
#define IRIS_PROPS_DECODE_ORDER      0u
#define IRIS_PROPS_DISPLAY_ORDER     64u
static uint32_t iris_props = IRIS_PROPS_DECODE_ORDER, iris_stage_mode;
static uint32_t iris_comv_count = IRIS_DEC_COMV_COUNT;
static uint32_t iris_trace;
static bool iris_av1_allowed;        /* (2026-12-18) set by the boot argument below it */
static bool iris_session_args_read;

static void
iris_session_args(void)
{
	int32_t n;

	if (iris_session_args_read) return;
	iris_session_args_read = true;
	/* (0 is a word too: the reference port's set, the decode order) */
	if (PE_parse_boot_argn("iris_props", &n, sizeof(n)) && n >= 0) iris_props = (uint32_t)n;
	if (PE_parse_boot_argn("iris_stage", &n, sizeof(n)) && n > 0) iris_stage_mode = 1u;
	if (PE_parse_boot_argn("iris_comv", &n, sizeof(n)) && n >= 1 && n <= 32) iris_comv_count = (uint32_t)n;
	if (PE_parse_boot_argn("iris_trace", &n, sizeof(n)) && n > 0) iris_trace = 1u;
	/*
	 * iris_av1=1 lets an AV1 session be tried on the tablet's video firmware, which by default is not asked: the firmware of 2024-07-24
	 * (video-firmware.3.4-83d88af) cannot make an AV1 session -- any second packet of the session is fatal to it (752, 778, 785-789; 793 too, with
	 * the packets one to a header as Linux's driver writes them) -- and the tablet's own Android registers no hardware AV1 decoder with it; tried, it dies.
	 */
	if (PE_parse_boot_argn("iris_av1", &n, sizeof(n)) && n > 0) iris_av1_allowed = true;
}

bool
iris_av1_permitted(void)
{
	iris_session_args();
	return iris_av1_allowed;
}

/* A picture buffer given to the firmware (said with iris_trace=1: by which way of the three). */
static bool
iris_queue_raw(struct iris_session *s, uint32_t index, const char *way)
{
	if (iris_trace != 0) {
		iris_say("picture buffer queued sid=%u index=%u by %s (draining=%u last=%u)\n", s->wire_session_id, index, way,
		    s->draining, s->drain_last);
	}
	return iris_queue_buffer(s->wire_session_id, HFI_PORT_RAW, HFI_BUFFER_RAW, index, s->raw[index].iova,
	    s->raw[index].size, 0, 0);
}

/* The decoder's internal buffers, in the order they are laid out and published (the encoder has its own six: iris_enc.inc). */
enum {
	IRIS_INTERNAL_BIN, IRIS_INTERNAL_COMV, IRIS_INTERNAL_NON_COMV, IRIS_INTERNAL_LINE, IRIS_INTERNAL_PERSIST,
	IRIS_INTERNAL_PARTIAL, IRIS_INTERNAL_DPB,   /* the DPB the last: made anew when the firmware asks for more pictures */
	IRIS_INTERNAL_COUNT
};

/*
 * The decoder's buffers by the VPU 3.x formulas (iris_vpu_buf_size(): iris_vpu_buffer.c's hfi_buffer_*), the pipe count being
 * the tablet's two (num_vpp_pipe: the reference port's VPU 3.5 has four) where a formula has one. H.264 and HEVC as since the
 * driver's first day; VP9 and AV1 since 2026-12-17, each as Linux has it -- and where the codec has none of a kind the size is 0
 * and none is made (Linux: iris_create_internal_buffer() has "if (!buffers->size) return 0"): VP9 no COMV and no NON_COMV, AV1
 * no NON_COMV. The sixth is the PARTIAL one (HFI_BUFFER_PARTIAL_DATA: Linux's "buffer for AV1 IBC data"), by the AV1 formula.
 * The BIN buffer's: size_h264d_hw_bin_buffer() -- the header's and the residual's shares, yuv * ratio and yuv * (4 - ratio),
 * each divided by the pipes and multiplied back, which cancels; so the 4 here is the ratio's denominator and not a pipe count.
 * Run 368 had it taken for one, and the buffer at half: the firmware refused START with HFI_ERROR_INSUFFICIENT_RESOURCES.
 */
static void
iris_internal_sizes(const struct iris_session *s, uint32_t w, uint32_t h, uint32_t sizes[IRIS_INTERNAL_COUNT])
{
	const bool vp9 = s->codec_type == IRIS_CODEC_VP9, av1 = s->codec_type == IRIS_CODEC_AV1, vpx = vp9 || av1;
	uint32_t mw = (w + 15u) / 16u, mh = (h + 15u) / 16u;
	uint32_t pixels = iris_align(w, 16u) * iris_align(h, 16u);
	uint32_t yuv = (pixels < 1280u * 736u ? 1280u * 736u : pixels) * 3u / 2u;
	uint32_t bin = 0, non_comv = 0, line, persist, partial = 0;
	uint32_t qp = iris_align(((w + 63u) / 64u) * ((h + 63u) / 64u) * 128u, 256u);
	uint32_t meta = iris_align(iris_align(h, 16u) * 32u, 256u);
	uint32_t top = iris_align(iris_align(w, 32u) / 32u * 256u, 256u) + 31u * 256u;
	if (top < 32u * iris_align(h, 8u)) top = 32u * iris_align(h, 8u);
	uint32_t vpss = 2u * top + 2u * iris_align(iris_align(h, 8u) / 2u * 64u, 32u);
	uint32_t hdr_ratio = s->codec_type == IRIS_CODEC_H264 ? 1u : 2u;
	if (vpx) {
		if (vp9) {
			/* hfi_buffer_bin_vp9d(): the header's 1 and the residual's 3 of half the picture (VPX_DECODER_FRAME_BIN_...), at
			 * two frames in the buffer (VPX_DECODER_FRAME_CONCURENCY_LVL 2), a picture of 1280 x 736 at the least */
			uint32_t m = pixels * 3u / 2u;

			if (m < 1280u * 736u * 3u / 2u) m = 1280u * 736u * 3u / 2u;
			bin = (iris_align(m * 1u / 2u * 2u / IRIS_VPP_PIPES, 256u) +
			    iris_align(m * 3u / 2u * 2u / IRIS_VPP_PIPES, 256u)) * IRIS_VPP_PIPES;
		} else {
			/* size_av1d_hw_bin_buffer(): AV1_CABAC_HDR_RATIO_HD_TOT 2 and AV1_CABAC_RES_RATIO_HD_TOT 2 of the picture */
			bin = (iris_align(yuv * 2u / IRIS_VPP_PIPES, 256u) + iris_align(yuv * 2u / IRIS_VPP_PIPES, 256u)) * IRIS_VPP_PIPES;
		}
	} else {
		bin = (iris_align(yuv * hdr_ratio / 4u, 256u) + iris_align(yuv * (4u - hdr_ratio) / 4u, 256u)) * 4u;
	}
	uint32_t recon = iris_align(iris_align(h, 8u) / 2u * 64u, 32u);       /* size_vpxd_lb_recon_dma_metadata_wr */
	if (vp9) {
		/* hfi_iris3_vp9d_lb_size(), and hfi_buffer_line_vp9d(): with the pictures out linear (is_opb: here, apart from the DPB)
		 * the vpss line buffers too, and 4096 */
		uint32_t h16 = (h + 15u) / 16u;
		uint32_t w64 = iris_align(iris_align(w, 8u), 64u);

		line = iris_align(h16 * 64u, 256u) * IRIS_VPP_PIPES +                   /* size_vpxd_lb_fe_left_ctrl: 64 a line of 16 rows */
		    iris_align(h16 * 16u, 256u) * IRIS_VPP_PIPES +                   /* size_vpxd_lb_se_left_ctrl: 16 */
		    iris_align((w64 >> 6) * 64u * 8u + 256u, 256u) +                 /* size_vp9d_lb_vsp_top */
		    iris_align((iris_align(w, 64u) + 8u) * 10u * 2u, 256u) +        /* size_vpxd_lb_fe_top_ctrl */
		    2u * iris_align(recon, 256u) + iris_align(((w + 15u) >> 4) * 64u, 256u) +   /* size_vpxd_lb_se_top_ctrl */
		    iris_align((w64 >> 6) * 176u, 256u) +                           /* size_vp9d_lb_pe_top_data */
		    iris_align((w64 + 8u) * 10u * 2u, 256u) +                       /* size_vp9d_lb_fe_top_data */
		    iris_align(qp, 256u) + vpss + 4096u;
		vpss = 0;
		/* hfi_buffer_persist_vp9d(): the probability tables (36 of 3840), the frame information of an 8K picture
		 * (hfi_iris3_vp9d_comv_size()), a superframe's header, the uncompressed header, and the frames' information (32 of 6144) */
		persist = iris_align(36u * 3840u, 256u) + iris_align(((8192u + 63u) >> 6) * ((4320u + 63u) >> 6) * 8u * 8u * 2u * 8u, 256u) +
		    iris_align(34u, 256u) + iris_align(3u * 128u, 256u) +
		    iris_align(32u * iris_align(32u * 4u * 4u, 32u), 256u) + iris_align(32u * 6144u, 256u) + 4u * 1024u;
	} else if (av1) {
		/* hfi_buffer_line_av1d() */
		uint32_t w128 = iris_align(w, 128u), h128 = iris_align(h, 128u);
		uint32_t fe_top_data = w128 * ((16u * 10u) >> 3) + w128 / 2u * ((16u * 6u) >> 3) * 2u;
		uint32_t fe_left_data = 32u * (h128 + h128 / 64u * 16u) + 16u * (h128 / 2u + h128 / 64u * 8u) * 2u +
		    24u * (h128 + h128 / 64u * 16u) + 24u * (h128 / 2u + h128 / 64u * 12u) * 2u +
		    24u * (h128 + h128 / 64u * 16u) + 16u * (h128 + h128 / 64u * 16u) +
		    16u * (h128 / 2u + h128 / 64u * 12u) * 2u;
		uint32_t wr8 = (iris_align(w, 128u) + 31u) / 32u + 63u;            /* size_av1d_lb_opb_wr1_nv12_ubwc: tiles of 32, 64 columns at most */
		uint32_t wr10 = (iris_align(w, 256u) + 47u) / 48u + 63u;          /* size_av1d_lb_opb_wr1_tp10_ubwc: tiles of 48 */

		line = iris_align(fe_top_data, 256u) + iris_align(10u * ((w + 63u) / 64u) * 128u / 8u, 256u) +
		    iris_align(fe_left_data, 256u) * IRIS_VPP_PIPES +
		    iris_align(16u * (h128 / 16u + h128 / 64u) + 3u * 16u * (h128 / 64u), 256u) * IRIS_VPP_PIPES +
		    iris_align(((h + 15u) / 16u) * 16u, 256u) * IRIS_VPP_PIPES + iris_align(((w + 7u) / 8u) * 16u, 256u) +
		    iris_align(iris_max3(((w + 15u) / 16u) * 96u, ((w + 31u) / 32u) * 192u, ((w + 63u) / 64u) * 384u), 256u) +
		    iris_align(iris_max2(((w + 63u) / 64u) * 1280u, ((w + 127u) / 128u) * 2304u), 256u) +
		    iris_align(recon, 256u) * 2u + iris_align(qp, 256u);
		line = iris_align(line + iris_max2(wr8, wr10) * 256u, 256u);
		/* is_opb (the pictures out linear): the vpss line buffers, and the whole doubled */
		line = iris_align((line + vpss) * 2u, 256u);
		vpss = 0;
		/* hfi_buffer_persist_av1d(0, 0, 0): two sequence headers, the metadata (of the pictures too), the tile offsets and the
		 * quantizer matrices of sixteen pictures, and sixteen frame headers with two probability tables each */
		persist = iris_align(768u * 2u + 512u + 16u * (65536u + 3328u) + 16u * (1280u + 2u * 22784u) + 4u * 1024u + 512u * 16u, 256u);
	} else if (s->codec_type == IRIS_CODEC_H264) {
		uint32_t slices = iris_align(h, 32u) / 16u * 48u;
		if (slices > 1800u) slices = 1800u;
		non_comv = iris_align(slices * 128u, 256u) + iris_align(slices * 512u, 256u) + 32u * 2048u;
		line = iris_align(640u * iris_align(w, 16u) * 3u, 256u) +
		    iris_align(64u * mw, 256u) + iris_align(64u * mh, 256u) * IRIS_VPP_PIPES +
		    iris_align(16u * mw, 256u) + iris_align(16u * mh, 256u) * IRIS_VPP_PIPES +
		    iris_align(384u * mw, 256u) + iris_align(128u * mw, 256u) + 2u * meta + qp;
		persist = (256u + 32u) * 512u + 3328u * 66u + 32u * 4096u;
	} else {
		uint32_t lcw = iris_align(w, 64u) / 16u, lch = iris_align(h, 64u) / 16u;
		uint32_t slices = iris_align(lcw * lch * 32u, 256u);
		if (slices > 3601u) slices = 3601u;
		uint32_t vpp = 2u * iris_align(slices, 4u) * 256u;
		if (vpp > 0x100000u) vpp = 0x100000u;
		non_comv = iris_align(2u * slices * 64u, 256u) + iris_align(vpp, 256u) +
		    iris_align(32u * 20u * 22u * 4u, 256u) + iris_align(4u * lcw * lch, 256u) +
		    32u * 2048u + 4096u;
		line = iris_align(640u * (iris_align(w, 64u) + 8u) * 2u, 256u) +
		    iris_align(64u * lcw, 256u) + iris_align(64u * lch, 256u) * IRIS_VPP_PIPES +
		    iris_align(((h + 63u) / 8u) * 16u, 256u) * IRIS_VPP_PIPES + iris_align(128u * mw, 256u) +
		    iris_align(384u * mw, 256u) + iris_align(((w + 63u) / 64u) * 128u, 256u) +
		    iris_align(((h + 63u) / 64u) * 128u, 256u) * IRIS_VPP_PIPES + 4u * meta + qp;
		persist = 100u * 1024u + 48u * 3072u + (128u * 32u + 1u) * 4u + 32u * 4096u;
	}
	if (vpx) {
		/* hfi_buffer_ibc_av1d(): size_av1d_ibc_nv12_ubwc and size_av1d_ibc_tp10_ubwc, the larger: the picture in UBWC tiles and
		 * its metadata planes (of 64 by 16 metas) */
		uint32_t yw = iris_align(w, 128u), yh = iris_align(h, 32u), uvh = iris_align((h + 1u) / 2u, 32u);
		uint32_t nv12 = iris_align(yw * yh, 4096u) + iris_align(yw * uvh, 4096u) +
		    iris_align(iris_align((w + 31u) / 32u, 64u) * iris_align((h + 7u) / 8u, 16u), 4096u) +
		    iris_align(iris_align(((w + 1u) / 2u + 15u) / 16u, 64u) * iris_align(((h + 1u) / 2u + 7u) / 8u, 16u), 4096u);
		uint32_t stride = iris_align(iris_align(w, 192u) * 4u / 3u, 256u);
		uint32_t tp10 = iris_align(stride * iris_align(h, 16u), 4096u) + iris_align(stride * iris_align((h + 1u) / 2u, 16u), 4096u) +
		    iris_align(iris_align((w + 47u) / 48u, 64u) * iris_align((h + 3u) / 4u, 16u), 4096u) +
		    iris_align(iris_align(((w + 1u) / 2u + 23u) / 24u, 64u) * iris_align(((h + 1u) / 2u + 3u) / 4u, 16u), 4096u);
		partial = iris_align(iris_max2(nv12, tp10), 256u);
	}
	sizes[IRIS_INTERNAL_COMV] = vp9 ? 0u : iris_comv_size(s, w, h, iris_comv_count);
	sizes[IRIS_INTERNAL_NON_COMV] = vpx ? 0u : iris_align(non_comv, 65536u);
	sizes[IRIS_INTERNAL_LINE] = iris_align(line + vpss, 65536u);
	sizes[IRIS_INTERNAL_PERSIST] = iris_align(persist, 65536u);
	sizes[IRIS_INTERNAL_BIN] = iris_align(bin, 65536u);
	sizes[IRIS_INTERNAL_PARTIAL] = iris_align(partial, 65536u);
	sizes[IRIS_INTERNAL_DPB] = iris_align(s->dpb_frame_size * (av1 ? IRIS_AV1_DPB_COUNT : IRIS_DPB_POOL_COUNT), 65536u);
}

static int
iris_alloc_session_buffers(struct iris_session *s)
{
	if ((s->width & 1u) != 0 || (s->height & 1u) != 0) return EOPNOTSUPP;
	s->y_stride = iris_align(s->width, 128u);
	s->y_scanlines = iris_align(s->height, 32u);
	s->uv_stride = s->y_stride;
	s->uv_scanlines = iris_align(s->height / 2u, 16u);
	s->raw_frame_size = iris_align(s->y_stride * s->y_scanlines +
	    s->uv_stride * s->uv_scanlines, (uint32_t)PAGE_SIZE);
	s->dpb_frame_size = iris_qc08c_size(s);
	uint32_t sizes[IRIS_INTERNAL_COUNT];
	iris_internal_sizes(s, s->width, s->height, sizes);
	uint64_t total = 0;
	for (uint32_t i = 0; i < IRIS_INTERNAL_COUNT; i++) total += sizes[i];
	if (total > IRIS_IOVA_SESSION_STRIDE ||
	    (uint64_t)s->raw_frame_size * IRIS_RAW_POOL_COUNT > IRIS_IOVA_RAW_SESSION_STRIDE) {
		iris_say("static buffer range unsupported slot=%u internal=%llu raw=%u\n",
		    s->session_id, (unsigned long long)total, s->raw_frame_size);
		return EOPNOTSUPP;
	}
	struct iris_dma_buf *bufs[IRIS_INTERNAL_COUNT] = { &s->intern_bin, &s->intern_comv, &s->intern_non_comv,
		&s->intern_line, &s->intern_persist, &s->intern_partial, &s->intern_dpb };
	uint32_t slot = s->session_id - 1u;
	uint32_t cur = IRIS_IOVA_INTERNAL + slot * IRIS_IOVA_SESSION_STRIDE;
	for (uint32_t i = 0; i < IRIS_INTERNAL_COUNT; i++) {
		if (sizes[i] == 0) continue;        /* (the codec has none of the kind: nothing made, nothing published) */
		if (!iris_dma_alloc_map(bufs[i], cur, sizes[i], false)) return ENOMEM;
		cur += bufs[i]->size;
	}
	uint32_t bs = IRIS_IOVA_BITSTREAM + slot * IRIS_IOVA_BITSTREAM_STRIDE;
	if (!iris_dma_alloc_map(&s->bitstream, bs, IRIS_MAX_BITSTREAM_BYTES, true)) return ENOMEM;
	cur = IRIS_IOVA_RAW + slot * IRIS_IOVA_RAW_SESSION_STRIDE;
	for (uint32_t i = 0; i < IRIS_RAW_POOL_COUNT; i++) {
		if (!iris_dma_alloc_map(&s->raw[i], cur, s->raw_frame_size, true)) return ENOMEM;
		cur += s->raw[i].size;
		s->raw_count = i + 1u;
	}
	return 0;
}

enum {
	PSC_RES, PSC_CROP_LT, PSC_CROP_RB, PSC_DEPTH, PSC_CODED, PSC_MIN_COUNT,
	PSC_POC, PSC_PROFILE, PSC_LEVEL, PSC_TIER, PSC_COLOR,
	PSC_FILM_GRAIN, PSC_SUPERBLOCK      /* AV1: whether the stream has film grain, whether its super-blocks are 128 (the firmware's word) */
};
static int iris_psc_index(uint32_t type);

static const uint32_t iris_avc_change[] = {
	HFI_PROP_BITSTREAM_RESOLUTION, HFI_PROP_CROP_OFFSETS, HFI_PROP_LUMA_CHROMA_BIT_DEPTH,
	HFI_PROP_CODED_FRAMES, HFI_PROP_BUFFER_FW_MIN_OUTPUT_COUNT, HFI_PROP_PIC_ORDER_CNT_TYPE,
	HFI_PROP_PROFILE, HFI_PROP_LEVEL, HFI_PROP_SIGNAL_COLOR_INFO
};
static const uint32_t iris_hevc_change[] = {
	HFI_PROP_BITSTREAM_RESOLUTION, HFI_PROP_CROP_OFFSETS, HFI_PROP_LUMA_CHROMA_BIT_DEPTH,
	HFI_PROP_BUFFER_FW_MIN_OUTPUT_COUNT, HFI_PROP_PROFILE, HFI_PROP_LEVEL,
	HFI_PROP_TIER, HFI_PROP_SIGNAL_COLOR_INFO
};
/* VP9's and AV1's: Linux's dec_input_config_params_vp9 and _av1 -- what it asks to be told of a change of (and the
 * firmware reports at the first change, after the codec's headers: the two AV1 flags among them) */
static const uint32_t iris_vp9_change[] = {
	HFI_PROP_BITSTREAM_RESOLUTION, HFI_PROP_CROP_OFFSETS, HFI_PROP_LUMA_CHROMA_BIT_DEPTH,
	HFI_PROP_BUFFER_FW_MIN_OUTPUT_COUNT, HFI_PROP_PROFILE, HFI_PROP_LEVEL
};
static const uint32_t iris_av1_change[] = {
	HFI_PROP_BITSTREAM_RESOLUTION, HFI_PROP_CROP_OFFSETS, HFI_PROP_LUMA_CHROMA_BIT_DEPTH,
	HFI_PROP_BUFFER_FW_MIN_OUTPUT_COUNT, HFI_PROP_PROFILE, HFI_PROP_LEVEL, HFI_PROP_TIER,
	HFI_PROP_AV1_FILM_GRAIN_PRESENT, HFI_PROP_AV1_SUPER_BLOCK_ENABLED, HFI_PROP_SIGNAL_COLOR_INFO
};

static const uint32_t *
iris_change_props(const struct iris_session *s, uint32_t *count)
{
	switch (s->codec_type) {
	case IRIS_CODEC_H264: *count = 9u; return iris_avc_change;
	case IRIS_CODEC_VP9: *count = 6u; return iris_vp9_change;
	case IRIS_CODEC_AV1: *count = 10u; return iris_av1_change;
	default: *count = 8u; return iris_hevc_change;
	}
}

static bool
iris_subscribe_port(const struct iris_session *s, uint32_t port)
{
	const uint32_t sid = s->wire_session_id;
	uint32_t count;
	const uint32_t *props = iris_change_props(s, &count);
	uint32_t payload[12] = { HFI_MODE_PORT_SETTINGS_CHANGE };
	memcpy(payload + 1, props, count * sizeof(uint32_t));
	uint32_t flags = HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED;
	if (!pkt_send(sid, HFI_CMD_SUBSCRIBE_MODE, flags, HFI_PAYLOAD_U32_ARRAY,
	    port, payload, (count + 1u) * sizeof(uint32_t))) return false;
	/* Native AVC/HEVC input subscription publishes the initial output minimum. */
	if (port == HFI_PORT_BITSTREAM &&
	    !pkt_send_u32(sid, HFI_PROP_BUFFER_FW_MIN_OUTPUT_COUNT, HFI_HOST_FLAGS_NONE,
	    HFI_PAYLOAD_U32, port, 4u)) return false;
	if (port == HFI_PORT_RAW) {
		for (uint32_t i = 0; i < count; i++) {
			int index = iris_psc_index(props[i]);
			uint32_t info = index == PSC_CROP_LT ? HFI_PAYLOAD_64_PACKED : HFI_PAYLOAD_U32;
			uint32_t bytes = index == PSC_CROP_LT ? 8u : 4u;
			if (!pkt_send(sid, props[i], HFI_HOST_FLAGS_NONE, info, port,
			    &s->psc_values[index], bytes)) return false;
		}
	}
	payload[0] = HFI_MODE_PROPERTY;
	payload[1] = port == HFI_PORT_BITSTREAM ? HFI_PROP_NO_OUTPUT : HFI_PROP_PICTURE_TYPE;
	count = 2u;
	if (port == HFI_PORT_RAW && s->codec_type == IRIS_CODEC_H264) {
		payload[count++] = HFI_PROP_CABAC_SESSION;
	}
	if (port == HFI_PORT_RAW && s->codec_type == IRIS_CODEC_AV1) {
		payload[count++] = HFI_PROP_WORST_COMPRESSION_RATIO;    /* Linux's dec_output_prop_av1 */
		payload[count++] = HFI_PROP_WORST_COMPLEXITY_FACTOR;
	}
	return pkt_send(sid, HFI_CMD_SUBSCRIBE_MODE, flags, HFI_PAYLOAD_U32_ARRAY,
	    port, payload, count * sizeof(uint32_t));
}

static bool
iris_send_command(struct iris_session *s, uint32_t type, uint32_t port,
    uint32_t flags, uint32_t reason, uint32_t *id)
{
	struct iris_pkt_buf b;
	pkt_begin(&b, s->wire_session_id);
	bool added = type == HFI_CMD_RESUME ?
	    pkt_add_u32(&b, type, flags, HFI_PAYLOAD_U32, port, reason) :
	    pkt_add(&b, type, flags, HFI_PAYLOAD_NONE, port, NULL, 0);
	if (id != NULL) *id = g_iris.next_packet_id;
	return added && iris_cmdq_write(&b);
}

static bool
iris_start_port(struct iris_session *s, uint32_t port)
{
	if (!iris_subscribe_port(s, port) ||
	    !iris_send_command(s, HFI_CMD_START, port,
	    HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED, 0, NULL)) return false;
	/* Gen2 START has no synchronous session completion in the native driver. */
	s->started_ports |= 1u << port;
	return true;
}

static int
iris_psc_index(uint32_t type)
{
	switch (type) {
	case HFI_PROP_BITSTREAM_RESOLUTION: return PSC_RES;
	case HFI_PROP_CROP_OFFSETS: return PSC_CROP_LT;
	case HFI_PROP_LUMA_CHROMA_BIT_DEPTH: return PSC_DEPTH;
	case HFI_PROP_CODED_FRAMES: return PSC_CODED;
	case HFI_PROP_BUFFER_FW_MIN_OUTPUT_COUNT: return PSC_MIN_COUNT;
	case HFI_PROP_PIC_ORDER_CNT_TYPE: return PSC_POC;
	case HFI_PROP_PROFILE: return PSC_PROFILE;
	case HFI_PROP_LEVEL: return PSC_LEVEL;
	case HFI_PROP_TIER: return PSC_TIER;
	case HFI_PROP_SIGNAL_COLOR_INFO: return PSC_COLOR;
	case HFI_PROP_AV1_FILM_GRAIN_PRESENT: return PSC_FILM_GRAIN;
	case HFI_PROP_AV1_SUPER_BLOCK_ENABLED: return PSC_SUPERBLOCK;
	default: return -1;
	}
}

static int
iris_read_property(struct iris_session *s, const struct hfi_packet *pkt)
{
	int index = iris_psc_index(pkt->type);
	if (index < 0 || pkt->port != HFI_PORT_BITSTREAM ||
	    (pkt->flags & HFI_FW_FLAGS_INFORMATION) != 0) return 0;
	uint32_t size = index == PSC_CROP_LT ? 8u : 4u;
	/* VPU replies use U64 crop and 32_PACKED depth, coded-frame and color fields. */
	bool info_ok = index == PSC_RES ? (pkt->payload_info == HFI_PAYLOAD_32_PACKED ||
	    pkt->payload_info == HFI_PAYLOAD_U32) :
	    index == PSC_CROP_LT ? (pkt->payload_info == HFI_PAYLOAD_U64 ||
	    pkt->payload_info == HFI_PAYLOAD_64_PACKED) :
	    (pkt->payload_info == HFI_PAYLOAD_U32 || pkt->payload_info == HFI_PAYLOAD_U32_ENUM ||
	    ((index == PSC_DEPTH || index == PSC_CODED || index == PSC_COLOR) &&
	    pkt->payload_info == HFI_PAYLOAD_32_PACKED));
	if (!info_ok || pkt->size - sizeof(*pkt) < size) return EIO;
	if (s->closing && s->runtime_psc_rejected) return 0;
	memcpy(&s->psc_values[index], (const uint8_t *)pkt + sizeof(*pkt), size);
	s->psc_seen |= 1u << index;
	return 0;
}

/*
 * Input PSC reports the coded size and the crop to the display size: 1080p H.264 is coded as
 * 1920x1088 with 8 rows cropped at the bottom. CROP_OFFSETS packs left << 16 | top, then
 * right << 16 | bottom (msm_vdec.c). The native driver adopts the coded size and recreates the
 * input internal buffers (msm_vdec_input_port_settings_change); here the buffers and RAW layout
 * allocated at open must already fit it, and the crop must leave exactly the session size at
 * the top left, which is the window iris_copy_decoded_nv12 copies.
 */
static bool
iris_psc_geometry_ok(const struct iris_session *s)
{
	uint32_t coded_w = s->psc_values[PSC_RES] >> 16, coded_h = s->psc_values[PSC_RES] & 0xffffu;
	uint32_t right = s->psc_values[PSC_CROP_RB] >> 16, bottom = s->psc_values[PSC_CROP_RB] & 0xffffu;
	if (s->psc_values[PSC_CROP_LT] != 0 || coded_w < s->width || coded_h < s->height ||
	    coded_w - s->width != right || coded_h - s->height != bottom ||
	    iris_align(coded_w, 128u) != s->y_stride || iris_align(coded_h, 32u) != s->y_scanlines ||
	    iris_align(coded_h / 2u, 16u) != s->uv_scanlines) return false;
	uint32_t sizes[IRIS_INTERNAL_COUNT];
	iris_internal_sizes(s, coded_w, coded_h, sizes);
	const struct iris_dma_buf *bufs[] = { &s->intern_bin, &s->intern_comv, &s->intern_non_comv,
		&s->intern_line, &s->intern_persist, &s->intern_partial };
	for (uint32_t i = 0; i < 6u; i++) {
		if (sizes[i] > bufs[i]->size) return false;
	}
	return true;
}

static int iris_reallocate_dpb(struct iris_session *s, uint32_t dpb_count);
static int iris_negotiate_comv(struct iris_session *s, uint32_t count);
static int iris_reconfigure_p010(struct iris_session *s, uint32_t raw_target, uint32_t dpb_count);

static int
iris_start_output(struct iris_session *s)
{
	/* What the firmware is waited for to say of the stream: Linux's lists of each codec's (iris_change_props()) -- VP9's has
	 * neither the tier nor the colour -- and H.264's the coded frames and the order of its pictures; AV1's the tier, as HEVC's */
	uint32_t required = (1u << PSC_RES) | (1u << PSC_CROP_LT) | (1u << PSC_DEPTH) |
	    (1u << PSC_MIN_COUNT) | (1u << PSC_PROFILE) | (1u << PSC_LEVEL);
	const bool vpx = s->codec_type == IRIS_CODEC_VP9 || s->codec_type == IRIS_CODEC_AV1, av1 = s->codec_type == IRIS_CODEC_AV1;
	if (s->codec_type != IRIS_CODEC_VP9) required |= 1u << PSC_COLOR;
	required |= s->codec_type == IRIS_CODEC_H264 ?
	    (1u << PSC_CODED) | (1u << PSC_POC) : s->codec_type == IRIS_CODEC_VP9 ? 0u : 1u << PSC_TIER;
	uint32_t count = s->psc_values[PSC_MIN_COUNT];
	/* ten bits a sample: HEVC's Main 10, VP9's profile 2, AV1's Main 10 */
	bool is_10bit = s->codec_type != IRIS_CODEC_H264 && s->psc_values[PSC_DEPTH] == 0x000a000au;
	bool depth_ok = s->psc_values[PSC_DEPTH] == 0x00080008u || is_10bit;
	iris_say("PSC sid=%u seen=0x%x required=0x%x resolution=0x%x crop=0x%x/0x%x depth=0x%x min=%u profile=%u level=%u%s%s\n",
	    s->wire_session_id, s->psc_seen, required, s->psc_values[PSC_RES],
	    s->psc_values[PSC_CROP_LT], s->psc_values[PSC_CROP_RB], s->psc_values[PSC_DEPTH], count, s->psc_values[PSC_PROFILE],
	    s->psc_values[PSC_LEVEL], (s->psc_seen & (1u << PSC_FILM_GRAIN)) != 0 ? " film grain per the firmware" : "",
	    (s->psc_seen & (1u << PSC_SUPERBLOCK)) != 0 ? " 128 super-blocks per the firmware" : "");
	if ((s->psc_seen & required) != required ||
	    !iris_psc_geometry_ok(s) ||
	    !depth_ok || count == 0 ||
	    count > IRIS_RAW_POOL_MAX || s->raw_frame_size == 0 ||
	    (uint64_t)s->raw_frame_size * count > IRIS_IOVA_RAW_SESSION_STRIDE ||
	    s->dpb_frame_size == 0 ||
	    (s->codec_type == IRIS_CODEC_H264 && (s->psc_values[PSC_CODED] & 1u) == 0)) {
		s->psc_rejected = true;
		return EOPNOTSUPP;
	}
	/* How many of each, Linux's way (iris_vpu_dpb_count(), output_min_count()): the count the firmware gave is the DPB's --
	 * AV1's is eleven whatever it says --; the pictures handed out are at the most four for VP9 and AV1 in the split mode (the
	 * pictures come out linear, apart from the DPB: here), the count itself for the others */
	uint32_t dpb_count = av1 ? IRIS_AV1_DPB_COUNT : count;
	uint32_t raw_target = vpx ? (count < IRIS_RAW_POOL_COUNT ? count : IRIS_RAW_POOL_COUNT) :
	    (count < IRIS_RAW_POOL_COUNT ? IRIS_RAW_POOL_COUNT : count);
	if (is_10bit) {
		int p010_err = iris_reconfigure_p010(s, raw_target, dpb_count);
		if (p010_err != 0) return p010_err;
	} else if (dpb_count > IRIS_DPB_POOL_COUNT &&
	    s->intern_dpb.size / s->dpb_frame_size >= IRIS_DPB_POOL_COUNT) {
		int dpb_err = iris_reallocate_dpb(s, dpb_count);
		if (dpb_err != 0) return dpb_err;
	}
	if (dpb_count > s->intern_dpb.size / s->dpb_frame_size || s->dpb_frame_size == 0) {
		s->psc_rejected = true;
		return EOPNOTSUPP;
	}
	/* Keep the initial RAW allocations and add the buffers required by input PSC. */
	while (s->raw_count < raw_target) {
		uint32_t i = s->raw_count;
		uint32_t address = IRIS_IOVA_RAW + (s->session_id - 1u) *
		    IRIS_IOVA_RAW_SESSION_STRIDE + i * s->raw_frame_size;
		if (!iris_dma_alloc_map(&s->raw[i], address, s->raw_frame_size, true)) return ENOMEM;
		s->raw_count++;
	}
	uint32_t hfi_y_stride = s->is_10bit ? (s->y_stride / 2u) : s->y_stride;
	uint32_t hfi_uv_stride = s->is_10bit ? (s->uv_stride / 2u) : s->uv_stride;
	uint32_t stride_scan[2] = { (hfi_y_stride << 16) | s->y_scanlines,
		(hfi_uv_stride << 16) | s->uv_scanlines };
	if (!pkt_send_u32(s->wire_session_id, HFI_PROP_OPB_ENABLE, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_RAW, 1u) ||
	    !pkt_send_u32(s->wire_session_id, HFI_PROP_COLOR_FORMAT, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32_ENUM,
	    HFI_PORT_RAW, s->is_10bit ? HFI_COLOR_FMT_P010 : HFI_COLOR_FMT_NV12) ||
	    !pkt_send(s->wire_session_id, HFI_PROP_LINEAR_STRIDE_SCANLINE, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_64_PACKED,
	    HFI_PORT_RAW, stride_scan, sizeof(stride_scan))) return EIO;
	int comv_error = iris_negotiate_comv(s, count);
	if (comv_error != 0) return comv_error;
	/* Initial PSC resumes input before RAW START; DPB is queued after RAW START. */
	if (!iris_send_command(s, HFI_CMD_RESUME, HFI_PORT_BITSTREAM,
	    HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED, HFI_CMD_SETTINGS_CHANGE, NULL) ||
	    !iris_start_port(s, HFI_PORT_RAW)) return EIO;
	s->dpb_count = dpb_count;
	for (uint32_t i = 0; i < dpb_count; i++) {
		if (!iris_queue_buffer(s->wire_session_id, HFI_PORT_RAW, HFI_BUFFER_DPB, i,
		    s->intern_dpb.iova + i * s->dpb_frame_size, s->dpb_frame_size, 0, 0)) return EIO;
	}
	for (uint32_t i = 0; i < s->raw_count; i++) {
		if (!iris_queue_raw(s, i, "the raw port's start")) return EIO;
		s->raw_state[i] = IRIS_RAW_QUEUED;
	}
	iris_say("RAW published sid=%u ports=0x%x dpb=%u frame=%u raw=%u\n",
	    s->wire_session_id, s->started_ports, dpb_count, s->dpb_frame_size, s->raw_count);
	return 0;
}

struct iris_reply_wait {
	uint32_t session_id, type, packet_id, port;
	bool done;
};

static struct iris_session *
iris_wire_session(uint32_t session_id)
{
	for (uint32_t i = 0; i < IRIS_MAX_SESSIONS; i++) {
		struct iris_session *s = &g_iris.sessions[i];
		if (s->active && s->wire_session_id == session_id) return s;
	}
	return NULL;
}

static void
iris_protocol_fault(void)
{
	g_iris.hw_ready = false;
	for (uint32_t i = 0; i < IRIS_MAX_SESSIONS; i++) {
		if (g_iris.sessions[i].active) g_iris.sessions[i].error = EIO;
	}
	iris_drain_dbgq();
}

#include "iris_buffers.inc"

static int iris_enc_dispatch_message(const uint8_t *msg, uint32_t len, struct iris_session *s,
    struct iris_session *target);

static int
iris_dispatch_message(const uint8_t *msg, uint32_t len, struct iris_session *target,
    struct iris_reply_wait *wait)
{
	if (!iris_validate_message(msg, len)) {
		iris_say("invalid response len=%u; DMA retained\n", len);
		iris_protocol_fault();
		return EIO;
	}
	const struct hfi_header *hdr = (const struct hfi_header *)msg;
	struct iris_session *s = iris_wire_session(hdr->session_id);
	if (s != NULL && s->encoder) {
		return iris_enc_dispatch_message(msg, len, s, target);
	}
	/* Validate the entire reply and process errors before changing ownership or completing a wait. */
	bool said = false;
	for (uint32_t off = sizeof(*hdr); off < len; ) {
		const struct hfi_packet *pkt = (const struct hfi_packet *)(msg + off);
		bool system = (pkt->flags & HFI_FW_FLAGS_SYSTEM_ERROR) != 0 ||
		    (pkt->type > HFI_SYSTEM_ERROR_BEGIN && pkt->type < HFI_SYSTEM_ERROR_END);
		bool session = (pkt->flags & HFI_FW_FLAGS_SESSION_ERROR) != 0 ||
		    (pkt->type > HFI_SESSION_ERROR_BEGIN && pkt->type < HFI_SESSION_ERROR_END);
		if (!said && (system || session)) {
			/* every packet of a message the firmware marked: what else it says, and what its buffers are */
			said = true;
			for (uint32_t o = sizeof(*hdr); o < len; ) {
				const struct hfi_packet *p = (const struct hfi_packet *)(msg + o);
				iris_say("in the message sid=%u hdr=%u: type=0x%08x id=%u port=%u flags=0x%x info=%u size=%u\n",
				    hdr->session_id, hdr->header_id, p->type, p->packet_id, p->port, p->flags, p->payload_info, p->size);
				if (s != NULL) {
#if HAKIOS_IRIS_BUFFER_DIAGNOSTICS
					iris_trace_buffer_identity(s, hdr, p);
#endif
				}
				o += p->size;
			}
		}
		if (system) {
			iris_say("system error sid=%u type=0x%x flags=0x%x\n", hdr->session_id, pkt->type, pkt->flags);
			iris_protocol_fault();
			return EIO;
		}
		if (session) {
			iris_say("session error sid=%u type=0x%x flags=0x%x\n", hdr->session_id, pkt->type, pkt->flags);
			iris_drain_dbgq();
			if (s != NULL) {
				s->error = EIO;
				s->fw_session_error = true;
			}
		}
		off += pkt->size;
	}
	if (s == NULL) return 0;
	if (s->error != 0) return s == target ? s->error : 0;
	/* Native Gen2 clears DATA_CORRUPT before each message, then processes info before BUFFER. */
	bool psc = false, data_corrupt = false;
	for (uint32_t off = sizeof(*hdr); off < len; ) {
		const struct hfi_packet *pkt = (const struct hfi_packet *)(msg + off);
		psc |= pkt->type == HFI_CMD_SETTINGS_CHANGE && pkt->port == HFI_PORT_BITSTREAM;
		data_corrupt |= pkt->type == HFI_INFO_DATA_CORRUPT;
		off += pkt->size;
	}
	if (s->closing && s->runtime_psc_rejected) psc = false;
	bool runtime_psc = psc && !s->closing && (s->started_ports & (1u << HFI_PORT_RAW)) != 0;
	if (psc && s->closing) {
		s->error = EOPNOTSUPP;
		return s == target ? s->error : 0;
	}
	if (psc && !runtime_psc) {
		s->psc_seen = 0;
		memset(s->psc_values, 0, sizeof(s->psc_values));
	}
	for (uint32_t off = sizeof(*hdr); off < len; ) {
		const struct hfi_packet *pkt = (const struct hfi_packet *)(msg + off);
		if (iris_trace != 0 || s->response_logs < 32u || pkt->type == HFI_CMD_STOP || pkt->type == HFI_CMD_CLOSE ||
		    (s->draining && pkt->type == HFI_CMD_BUFFER) ||
		    (iris_trace != 0 && pkt->type == HFI_CMD_BUFFER && pkt->port == HFI_PORT_RAW)) {
			struct hfi_queue_header *qh = iris_qhdr(0u);
			iris_cache_clean_inval(qh, sizeof(*qh));
			iris_say("rx sid=%u hdr=%u type=0x%08x id=%u port=%u flags=0x%x info=%u cmdq=%u/%u\n",
			    hdr->session_id, hdr->header_id, pkt->type, pkt->packet_id, pkt->port,
			    pkt->flags, pkt->payload_info, qh->read_idx, qh->write_idx);
			s->response_logs++;
			if (iris_trace != 0 && pkt->type == HFI_CMD_BUFFER) {
#if HAKIOS_IRIS_BUFFER_DIAGNOSTICS
				iris_trace_buffer_identity(s, hdr, pkt);
#endif
			}
		}
		int error = iris_read_property(s, pkt);
#if HAKIOS_IRIS_BUFFER_DIAGNOSTICS
		if (pkt->type == HFI_INFO_DATA_CORRUPT)
			iris_say("data corrupt sid=%u hdr=%u port=%u flags=0x%x\n",
			    hdr->session_id, hdr->header_id, pkt->port, pkt->flags);
#endif
		if (pkt->type == HFI_INFO_BUFFER_OVERFLOW) error = EIO;
		if (pkt->type == HFI_INFO_HFI_FLAG_DRAIN_LAST && s->draining) s->drain_last = true;
		if (pkt->type == HFI_INFO_HFI_FLAG_PSC_LAST) {
			if (!s->closing && (s->started_ports & (1u << HFI_PORT_RAW)) != 0)
				s->runtime_psc_rejected = true;
			if (!(s->closing && s->runtime_psc_rejected)) error = EOPNOTSUPP;
		}
		if (error != 0) {
			if (s->error == 0) iris_trace_reply_error(s, hdr, pkt, error, "property");
			if (s->error == 0 || error != EOPNOTSUPP) s->error = error;
		}
		off += pkt->size;
	}
#if HAKIOS_IRIS_BUFFER_DIAGNOSTICS
	if (data_corrupt) {
		for (uint32_t off = sizeof(*hdr); off < len; ) {
			const struct hfi_packet *pkt = (const struct hfi_packet *)(msg + off);
			iris_trace_buffer_identity(s, hdr, pkt);
			off += pkt->size;
		}
	}
#endif
	if (runtime_psc && s->error == 0) {
		iris_say("runtime input PSC rejected sid=%u hdr=%u\n", hdr->session_id, hdr->header_id);
		s->runtime_psc_rejected = true;
		s->error = EOPNOTSUPP;
	}
	/* A malformed later property must also precede BUFFER ownership changes. */
	if (s->error != 0) return s == target ? s->error : 0;
	for (uint32_t off = sizeof(*hdr); off < len; ) {
		const struct hfi_packet *pkt = (const struct hfi_packet *)(msg + off);
		/* (a session the firmware gave up, on its way to the close: the buffers it hands back are not looked at) */
		if (pkt->type == HFI_CMD_BUFFER && !(s->closing && s->fw_session_error)) {
			s->error = iris_return_buffer(s, pkt, data_corrupt);
		}
		if (wait != NULL && hdr->session_id == wait->session_id && pkt->type == wait->type &&
		    pkt->packet_id == wait->packet_id && pkt->port == wait->port) {
			if ((pkt->flags & HFI_FW_FLAGS_SUCCESS) != 0) wait->done = true;
			else s->error = EIO;
		}
		if (s->draining && pkt->type == HFI_CMD_DRAIN && pkt->port == HFI_PORT_BITSTREAM &&
		    pkt->packet_id == s->drain_packet_id) {
			if ((pkt->flags & HFI_FW_FLAGS_SUCCESS) != 0) s->drain_ack = true;
			else s->error = EIO;
		}
		if (s->error != 0) {
			iris_trace_reply_error(s, hdr, pkt, s->error, "buffer-or-ack");
			break;
		}
		off += pkt->size;
	}
	if (s->error == 0 && psc) s->error = iris_start_output(s);
	return s == target ? s->error : 0;
}

static int
iris_receive(struct iris_session *s, struct iris_reply_wait *wait)
{
	uint8_t msg[2048];
	uint32_t len = iris_msgq_read_one(msg, sizeof(msg));
	if (len == 0) return 0;
	int error = iris_dispatch_message(msg, len, s, wait);
	return error != 0 ? -error : 1;
}

static int
iris_wait_reply(struct iris_session *s, uint32_t type, uint32_t id, uint32_t port, uint32_t timeout_ms)
{
	struct iris_reply_wait wait = { s->wire_session_id, type, id, port, false };
	for (uint32_t i = 0; i < timeout_ms * 4u; i++) {
		if (s->error != 0) return s->error;
		int received = iris_receive(s, &wait);
		if (received < 0) return -received;
		if (wait.done) return 0;
		iris_sleep_us(250u);
	}
	struct hfi_queue_header *qh = iris_qhdr(0u);
	iris_cache_clean_inval(qh, sizeof(*qh));
	iris_say("timeout sid=%u type=0x%x id=%u port=%u cmdq=%u/%u; DMA retained\n",
	    s->wire_session_id, type, id, port, qh->read_idx, qh->write_idx);
	return ETIMEDOUT;
}

#include "iris_enc.inc"

int
iris_hfi_session_open(struct iris_session *s)
{
	uint32_t codec = s->codec_type == IRIS_CODEC_H264 ? HFI_CODEC_DECODE_AVC :
	    s->codec_type == IRIS_CODEC_HEVC ? HFI_CODEC_DECODE_HEVC :
	    s->codec_type == IRIS_CODEC_VP9 ? HFI_CODEC_DECODE_VP9 :
	    s->codec_type == IRIS_CODEC_AV1 ? HFI_CODEC_DECODE_AV1 : 0;
	if (codec == 0) return EOPNOTSUPP;
	const bool vpx = s->codec_type == IRIS_CODEC_VP9 || s->codec_type == IRIS_CODEC_AV1, av1 = s->codec_type == IRIS_CODEC_AV1;
	if (g_iris.next_wire_session_id == UINT32_MAX) return EBUSY;
	s->wire_session_id = ++g_iris.next_wire_session_id;
	iris_session_args();
	iris_say("open begin slot=%u wire=%u codec=%u width=%u height=%u (props=%#x stage=%u comv=%u)\n",
	    s->session_id, s->wire_session_id, s->codec_type, s->width, s->height, iris_props, iris_stage_mode, iris_comv_count);
	int error = iris_alloc_session_buffers(s);
	if (error != 0) return error;
	struct iris_pkt_buf b;
	uint32_t flags = HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED;
	/* OPEN addresses the core; the new wire session ID is its U32 payload. */
	pkt_begin(&b, 0u);
	if (!pkt_add_u32(&b, HFI_CMD_OPEN, flags, HFI_PAYLOAD_U32, HFI_PORT_NONE, s->wire_session_id) ||
	    !iris_cmdq_write(&b)) {
		return EIO;
	}
	s->opened = true;
	const uint32_t sid = s->wire_session_id;
	/* Decoder resolution uses U32; the encoder uses the 32_PACKED payload type. */
	/* The synchronous single-input interface uses the low-latency STAGE=1 (the reference port's finding) -- or, with
	 * iris_stage=1, Linux's rule of it. What Linux sends besides is by the bits of iris_props (iris_session_args()). */
	uint32_t stage = iris_stage_mode ? ((s->width < 1280u || s->height < 720u) ? 1u : 2u) : 1u;
	const uint32_t crop[2] = { 0u, 0u };
	/* Linux's defaults: H.264 high (4), HEVC's and VP9's main (0); AV1's main the firmware's own 0 too (its enum, and the stock driver's
	 * HFI_AV1_PROFILE_MAIN -- Linux gives V4L2's 1, the firmware's high). (2026-12-18: AV1's sessions are refused before this, the tablet's
	 * firmware of 2024-07-24 not making one; see iris_ioctl_open_session().) */
	const uint32_t profile = s->codec_type == IRIS_CODEC_H264 ? 4u : 0u;
	const uint32_t level = s->codec_type == IRIS_CODEC_H264 ? 18u : s->codec_type == IRIS_CODEC_AV1 ? 17u : 11u;
	/* ... and the level: V4L2's numbers, as Linux gives them -- 6.1 for H.264 (18), HEVC (11) and AV1 (17), 6.0 for VP9 (11) */
	const uint32_t pictures = av1 ? IRIS_AV1_DPB_COUNT : s->codec_type == IRIS_CODEC_VP9 ? 9u : 4u;   /* Linux's output_min_count() */
	const uint32_t color_info = 3u | (5u << 26);                            /* the colour "reserved", the format unsaid */
	bool ok = pkt_send_u32(sid, HFI_PROP_CODEC, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32_ENUM, HFI_PORT_NONE, codec) &&
	    pkt_send_u32(sid, HFI_PROP_DEC_DEFAULT_HEADER, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM, 0u) &&
	    pkt_send_u32(sid, HFI_PROP_BITSTREAM_RESOLUTION, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM,
		(s->width << 16) | s->height);
	if (ok && vpx) {
		/* VP9 and AV1 as Linux opens them: dec_input_config_params_vp9 and _av1 with the values it gives first (the crop
		 * nothing, eight bits, the pictures of output_min_count(), the profile and the level above, AV1's tier 0, its two
		 * flags 0 and the colour), and -- the loop of its caps -- the operating point 0 and no dynamic refresh */
		ok = pkt_send(sid, HFI_PROP_CROP_OFFSETS, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_64_PACKED, HFI_PORT_BITSTREAM, crop,
		    sizeof(crop)) &&
		    pkt_send_u32(sid, HFI_PROP_LUMA_CHROMA_BIT_DEPTH, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM,
			(8u << 16) | 8u) &&
		    pkt_send_u32(sid, HFI_PROP_BUFFER_FW_MIN_OUTPUT_COUNT, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM,
			pictures) &&
		    (!av1 ||
		    (pkt_send_u32(sid, HFI_PROP_TIER, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM, 0u) &&
		    pkt_send_u32(sid, HFI_PROP_AV1_DRAP_CONFIG, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM, 0u) &&
		    pkt_send_u32(sid, HFI_PROP_AV1_OP_POINT, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM, 0u) &&
		    pkt_send_u32(sid, HFI_PROP_AV1_FILM_GRAIN_PRESENT, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32_ENUM, HFI_PORT_BITSTREAM, 0u) &&
		    pkt_send_u32(sid, HFI_PROP_AV1_SUPER_BLOCK_ENABLED, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32_ENUM, HFI_PORT_BITSTREAM, 0u))) &&
		    pkt_send_u32(sid, HFI_PROP_PROFILE, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32_ENUM, HFI_PORT_BITSTREAM, profile) &&
		    pkt_send_u32(sid, HFI_PROP_LEVEL, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32_ENUM, HFI_PORT_BITSTREAM, level) &&
		    (!av1 || pkt_send_u32(sid, HFI_PROP_SIGNAL_COLOR_INFO, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_32_PACKED,
		    HFI_PORT_BITSTREAM, color_info));
	} else if (ok && (iris_props & 8u)) {
		ok = pkt_send(sid, HFI_PROP_CROP_OFFSETS, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_64_PACKED, HFI_PORT_BITSTREAM, crop,
		    sizeof(crop)) &&
		    pkt_send_u32(sid, HFI_PROP_LUMA_CHROMA_BIT_DEPTH, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM,
			(8u << 16) | 8u) &&
		    pkt_send_u32(sid, HFI_PROP_CODED_FRAMES, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM, 1u) &&
		    pkt_send_u32(sid, HFI_PROP_BUFFER_FW_MIN_OUTPUT_COUNT, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM,
			4u) &&
		    pkt_send_u32(sid, HFI_PROP_PIC_ORDER_CNT_TYPE, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM, 0u);
	}
	if (ok && !vpx && (iris_props & 16u)) {
		ok = pkt_send_u32(sid, HFI_PROP_PROFILE, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32_ENUM, HFI_PORT_BITSTREAM, profile) &&
		    pkt_send_u32(sid, HFI_PROP_LEVEL, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32_ENUM, HFI_PORT_BITSTREAM, level);
	}
	if (ok && !vpx && (iris_props & 32u)) {
		ok = pkt_send_u32(sid, HFI_PROP_SIGNAL_COLOR_INFO, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_32_PACKED, HFI_PORT_BITSTREAM,
		    color_info);
	}
	if (ok) {
		ok = ((iris_props & 64u) != 0 ||
		    pkt_send_u32(sid, HFI_PROP_DECODE_ORDER_OUTPUT, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM, 1u)) &&
		    pkt_send_u32(sid, HFI_PROP_STAGE, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_NONE, stage) &&
		    ((iris_props & 1u) == 0 ||
		    pkt_send_u32(sid, HFI_PROP_PIPE, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_NONE, IRIS_VPP_PIPES)) &&
		    ((iris_props & 2u) == 0 ||
		    pkt_send_u32(sid, HFI_PROP_BUFFER_HOST_MAX_COUNT, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM, 64u)) &&
		    ((iris_props & 4u) == 0 ||
		    pkt_send_u32(sid, HFI_PROP_DEC_START_FROM_RAP_FRAME, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM,
			1u)) &&
		    (s->codec_type == IRIS_CODEC_VP9 ||
		    pkt_send_u32(sid, HFI_PROP_COMV_BUFFER_COUNT, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_BITSTREAM,
			iris_comv_count)) &&      /* (VP9 has no COMV buffer: Linux sends the count when it queues one) */
		    (!vpx ||
		    (pkt_send_u32(sid, HFI_PROP_PIC_ORDER_CNT_TYPE, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_NONE, 1u) &&
		    pkt_send_u32(sid, HFI_PROP_CODED_FRAMES, HFI_HOST_FLAGS_NONE, HFI_PAYLOAD_U32, HFI_PORT_NONE, 1u)));
	}
	if (!ok) goto failed;
	const struct iris_dma_buf *bufs[] = { &s->intern_persist, &s->intern_bin, &s->intern_comv,
		&s->intern_non_comv, &s->intern_line, &s->intern_partial };
	const uint32_t types[] = { HFI_BUFFER_PERSIST, HFI_BUFFER_BIN, HFI_BUFFER_COMV,
		HFI_BUFFER_NON_COMV, HFI_BUFFER_LINE, HFI_BUFFER_PARTIAL_DATA };
	for (uint32_t i = 0; i < 6u; i++) {
		if (bufs[i]->size == 0) continue;     /* (the codec has none of the kind) */
		uint32_t port = types[i] == HFI_BUFFER_PERSIST ? HFI_PORT_NONE : HFI_PORT_BITSTREAM;
		if (!iris_queue_buffer(s->wire_session_id, port, types[i], 0u,
		    bufs[i]->iova, bufs[i]->size, 0u, 0u)) goto failed;
		iris_say("internal published sid=%u type=%u port=%u bytes=%u\n",
		    s->wire_session_id, types[i], port, bufs[i]->size);
	}
	if (!iris_start_port(s, HFI_PORT_BITSTREAM)) goto failed;
	iris_say("open published slot=%u wire=%u ports=0x%x; waiting for input PSC\n",
	    s->session_id, s->wire_session_id, s->started_ports);
	return 0;
failed:
	iris_say("open failed slot=%u wire=%u; closing published session\n", s->session_id, s->wire_session_id);
	return EIO;
}

static int
iris_copy_decoded_nv12(struct iris_session *s, uint32_t raw_idx, struct iris_decode_frame *req)
{
	const struct iris_dma_buf *rb = &s->raw[raw_idx];
	iris_cache_clean_inval((const void *)rb->kva, rb->size);

	uint32_t copy_w = s->width * (s->is_10bit ? 2u : 1u);
	uint32_t dst_stride = req->out_stride ? req->out_stride : s->y_stride;
	if (dst_stride < copy_w) {
		return EINVAL;
	}

	const uint8_t *src_y = (const uint8_t *)rb->kva;
	const uint8_t *src_uv = src_y + (size_t)s->y_stride * s->y_scanlines;
	uint32_t uv_rows = (s->height + 1u) / 2u;

	if (req->out_user_y != 0) {
		for (uint32_t row = 0; row < s->height; row++) {
			int err = copyout(src_y + (size_t)row * s->y_stride,
			    (user_addr_t)(req->out_user_y + (uint64_t)row * dst_stride), copy_w);
			if (err != 0) {
				return err;
			}
		}
	}
	if (req->out_user_uv != 0) {
		for (uint32_t row = 0; row < uv_rows; row++) {
			int err = copyout(src_uv + (size_t)row * s->uv_stride,
			    (user_addr_t)(req->out_user_uv + (uint64_t)row * dst_stride), copy_w);
			if (err != 0) {
				return err;
			}
		}
	}

	req->out_stride = dst_stride;
	req->flags = IRIS_FRAME_DECODED;
	return 0;
}

static int
iris_take_output(struct iris_session *s, struct iris_decode_frame *req)
{
	/* in the order the firmware gave them back */
	while (s->raw_returned_count != 0) {
		uint32_t i = s->raw_returned[s->raw_returned_head];
		s->raw_returned_head = (s->raw_returned_head + 1u) % IRIS_RAW_POOL_MAX;
		s->raw_returned_count--;
		bool corrupt = s->raw_state[i] == IRIS_RAW_RETURNED_CORRUPT;
		if (s->raw_state[i] != IRIS_RAW_RETURNED && !corrupt) continue;
		struct hfi_buffer *hb = &s->raw_done[i];
		bool decoded = !corrupt && hb->data_size != 0;
		if (!corrupt && !decoded) {
			/* neither shown nor counted: said, that a lost picture is known from its tag */
			iris_say("an empty picture came back sid=%u index=%u flags=0x%x tag=%llu draining=%u\n",
			    s->wire_session_id, i, hb->flags, (unsigned long long)hb->timestamp, s->draining);
		}
		if (corrupt && req != NULL) {
			req->flags = IRIS_FRAME_CORRUPT;
			req->out_tag = hb->timestamp;
		}
		if (decoded && req != NULL) {
			int error = iris_copy_decoded_nv12(s, i, req);
			if (error != 0) return -error;
			req->out_tag = hb->timestamp;
		}
		if (decoded) s->frames_out++;
		s->raw_state[i] = IRIS_RAW_HOST;
		if (iris_trace != 0) {
			iris_say("picture taken sid=%u index=%u tag=%llu decoded=%u corrupt=%u draining=%u last=%u closing=%u -> %s\n",
			    s->wire_session_id, i, (unsigned long long)hb->timestamp, decoded, corrupt, s->draining, s->drain_last,
			    s->closing, !s->closing && !s->drain_last ? "given to the firmware again" : "kept");
		}
		if (!s->closing && !s->drain_last) {
			if (!iris_queue_raw(s, i, "a picture taken")) return -EIO;
			s->raw_state[i] = IRIS_RAW_QUEUED;
		}
		if ((decoded || corrupt) && req != NULL) return 1;
	}
	return 0;
}

static int
iris_begin_drain(struct iris_session *s)
{
	if (s->draining) return 0;
	if (!iris_send_command(s, HFI_CMD_DRAIN, HFI_PORT_BITSTREAM,
	    HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED |
	    HFI_HOST_FLAGS_NON_DISCARDABLE, 0, &s->drain_packet_id)) return EIO;
	s->draining = true;
	s->drain_ack = false;
	s->drain_last = false;
	iris_say("drain published sid=%u id=%u\n", s->wire_session_id, s->drain_packet_id);
	return 0;
}

static int
iris_finish_drain(struct iris_session *s)
{
	if (!s->draining || !s->drain_ack || !s->drain_last || s->input_queued) return EBUSY;
	uint32_t flags = HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED;
	/* Publish host-owned output buffers before firmware resumes decoding. */
	for (uint32_t i = 0; i < s->raw_count; i++) {
		if (s->raw_state[i] != IRIS_RAW_HOST || (s->started_ports & (1u << HFI_PORT_RAW)) == 0) continue;
		if (!iris_queue_raw(s, i, "the drain's end")) return EIO;
		s->raw_state[i] = IRIS_RAW_QUEUED;
	}
	/* (each waited for, as the K90 port has it: the firmware answers a resume by handing back what it holds, and the
	 * close that follows is not to find that twice -- run 374) */
	uint32_t id = 0;
	if (!iris_send_command(s, HFI_CMD_RESUME, HFI_PORT_BITSTREAM, flags, HFI_CMD_DRAIN, &id)) return EIO;
	int error = iris_wait_reply(s, HFI_CMD_RESUME, id, HFI_PORT_BITSTREAM, 500u);
	if (error != 0) return error;
	if ((s->started_ports & (1u << HFI_PORT_RAW)) != 0) {
		if (!iris_send_command(s, HFI_CMD_RESUME, HFI_PORT_RAW, flags, HFI_CMD_DRAIN, &id)) return EIO;
		error = iris_wait_reply(s, HFI_CMD_RESUME, id, HFI_PORT_RAW, 500u);
		if (error != 0) return error;
	}
	s->draining = false;
	s->drain_ack = false;
	s->drain_last = false;
	iris_say("drain done sid=%u id=%u\n", s->wire_session_id, s->drain_packet_id);
	return 0;
}

static int
iris_collect_output(struct iris_session *s, struct iris_decode_frame *req, bool draining, bool poll)
{
	uint32_t loops = poll ? 4u : 1200u;
	for (uint32_t i = 0; i < loops; i++) {
		int received = iris_receive(s, NULL);
		if (received < 0) return -received;
		/* Ordinary submits must observe the exact input return before reusing its DMA region. */
		int output = 0;
		if (draining || poll || !s->input_queued) output = iris_take_output(s, req);
		if (output < 0) return -output;
		if (output > 0 && req != NULL) return 0;
		if (draining && s->drain_ack && s->drain_last && !s->input_queued) {
			int error = iris_finish_drain(s);
			if (error != 0) s->error = error;
			return error;
		}
		if (!draining && !poll && !s->input_queued && i > 20u && received == 0) {
			req->flags = IRIS_FRAME_NEED_MORE;
			return 0;
		}
		if (poll && received == 0) return 0;
		iris_sleep_us(250u);
	}
	if (poll && !draining) return 0;
	iris_say("collect timeout sid=%u input=%u drain=%u ack=%u last=%u; DMA retained\n",
	    s->wire_session_id, s->input_queued, s->draining, s->drain_ack, s->drain_last);
	iris_drain_dbgq();
	return ETIMEDOUT;
}

int
iris_hfi_decode_frame(struct iris_session *s, struct iris_decode_frame *req)
{
	uint32_t flags = req->flags;
	bool drain = (flags & IRIS_FRAME_DRAIN) != 0, poll = (flags & IRIS_FRAME_POLL) != 0;
	req->flags = 0;
	req->out_tag = 0;
	if (s->error != 0) return s->error;
	if (s->closing || (s->started_ports & (1u << HFI_PORT_BITSTREAM)) == 0) return EINVAL;
	if (drain) {
		int error = iris_begin_drain(s);
		if (error != 0) return error;
	} else if (!poll) {
		/* The single input region remains immutable until its exact BUFFER return. */
		if (s->input_queued || s->draining) return EBUSY;
		if (req->input_len == 0 || req->input_len > IRIS_MAX_BITSTREAM_BYTES - 512u ||
		    req->input_user_addr == 0) return EINVAL;
		int error = copyin((user_addr_t)req->input_user_addr, (void *)s->bitstream.kva, req->input_len);
		if (error != 0) return error;
		uint32_t bytes = iris_align(req->input_len, 256u);
		memset((void *)(s->bitstream.kva + req->input_len), 0, bytes - req->input_len);
		iris_cache_clean_inval((const void *)s->bitstream.kva, bytes);
		uint32_t index = s->next_input_idx;
		if (!iris_queue_buffer_ts(s->wire_session_id, HFI_PORT_BITSTREAM, HFI_BUFFER_BITSTREAM,
		    index, s->bitstream.iova, s->bitstream.size, req->input_len, req->in_tag, 0)) return EIO;
		s->next_input_idx++;
		s->input_queued = true;
		if (index < 4u) iris_say("input published sid=%u index=%u bytes=%u tag=%llu\n",
		    s->wire_session_id, index, req->input_len, (unsigned long long)req->in_tag);
		/* (one line in thirty: a film the system plays is heard of in the kernel's log, and its rate) */
		if ((index + 1u) % 30u == 0) {
			iris_say("pictures sid=%u: %u given, %u out\n", s->wire_session_id, index + 1u, s->frames_out);
		}
	}
	return iris_collect_output(s, req, drain, poll);
}

int
iris_hfi_session_flush(struct iris_session *s)
{
	if (s->error != 0) return s->error;
	if (s->closing) return EBUSY;
	if ((s->started_ports & (1u << HFI_PORT_BITSTREAM)) == 0) return 0;
	/* AVPlayer flushes before its first sample; without input PSC there is no DRAIN_LAST. */
	if (s->next_input_idx == 0) return 0;
	int error = iris_begin_drain(s);
	return error != 0 ? error : iris_collect_output(s, NULL, true, false);
}

int
iris_hfi_session_close(struct iris_session *s)
{
	s->closing = true;
	if (s->opened) {
		/* Host PSC rejection leaves DMA intact until the normal STOP/CLOSE ACKs.
		 * Firmware and protocol errors still keep the DMA. */
		if (s->psc_rejected && s->error == EOPNOTSUPP && g_iris.hw_ready &&
		    (s->started_ports & (1u << HFI_PORT_RAW)) == 0) s->error = 0;
		/*
		 * A session the firmware gave up itself is stopped and closed all the same (Linux sends HFI_CMD_CLOSE from its
		 * error state): the slot is given back when both are answered, and kept when they are not.
		 */
		if (s->fw_session_error && g_iris.hw_ready) s->error = 0;
		/* (an encoder's the same, whatever went wrong in it: its way is one picture in, one frame out, and nothing of a
		 * stream's is negotiated) */
		if (s->encoder && g_iris.hw_ready) s->error = 0;
		if (s->runtime_psc_rejected && s->error == EOPNOTSUPP && g_iris.hw_ready) s->error = 0;
		if (s->error != 0 || !g_iris.hw_ready) return s->error != 0 ? s->error : EIO;
		uint32_t flags = HFI_HOST_FLAGS_INTR_REQUIRED | HFI_HOST_FLAGS_RESPONSE_REQUIRED |
		    HFI_HOST_FLAGS_NON_DISCARDABLE;
		for (uint32_t port = HFI_PORT_BITSTREAM; port <= HFI_PORT_RAW; port++) {
			if ((s->started_ports & (1u << port)) == 0) continue;
			uint32_t id, serial = s->enc_reply_serial;
			if (!iris_send_command(s, HFI_CMD_STOP, port, flags, 0, &id)) return EIO;
			/* (an encoder's answers are told by their type and port: iris_enc_wait) */
			int error = s->encoder ? iris_enc_wait(s, HFI_CMD_STOP, port, serial, 500u) :
			    iris_wait_reply(s, HFI_CMD_STOP, id, port, 100u);
			if (error != 0) return error;
			s->started_ports &= ~(1u << port);
		}
		uint32_t id, serial = s->enc_reply_serial;
		if (!iris_send_command(s, HFI_CMD_CLOSE, HFI_PORT_NONE, flags, 0, &id)) return EIO;
		int error = s->encoder ? iris_enc_wait(s, HFI_CMD_CLOSE, HFI_PORT_NONE, serial, 500u) :
		    iris_wait_reply(s, HFI_CMD_CLOSE, id, HFI_PORT_NONE, 100u);
		if (error != 0) return error;
		s->opened = false;
		s->input_queued = false;
	}
	if (!iris_free_session_buffers(s)) {
		iris_say("close retained slot=%u wire=%u: TLB synchronization failed\n",
		    s->session_id, s->wire_session_id);
		return EIO;
	}
	iris_say("close done slot=%u wire=%u\n", s->session_id, s->wire_session_id);
	return 0;
}
