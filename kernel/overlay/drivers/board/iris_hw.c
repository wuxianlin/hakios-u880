/*
 * The Alldocube U880's hardware video decoder brought up (Qualcomm's Iris, VPU 3.3):
 *   - the firmware found lazily (fw/vpu30_2v.mbn through hakios_image_file)
 *   - the ELF32/ELF64 MBN parser, and Qualcomm's PAS 9: the image into its own 8 MB, authenticated, out of reset
 *   - RPMh's votes (MMCX, MXC), the SoC's clock controller's two video gates, the video clock controller (PLL0,
 *     the core clock's source, the two domains), the decoder's three resets and its clocks
 *   - the apps SMMU: a context of three levels and 39 bits for streams 0x1940 and 0x1947
 *   - the one preset register, the HFI queue table, the CTRL_INIT handshake
 *
 * The order is Linux's for this SoC -- drivers/media/platform/qcom/iris with iris_vpu33_ops (iris_core_init(),
 * iris_vpu_power_on(), iris_vpu_boot_firmware()); the clock controller as drivers/clk/qcom/videocc-sm8550.c has it
 * for "qcom,sm8650-videocc", which is what the tablet's own tree names the block (gdsc.c for the domains,
 * clk-alpha-pll.c for PLL0, clk-rcg2.c for the source) -- with which the tablet's mainline port runs the decoder.
 * The reference port, where this file's protocol and session engine come from, has a VPU 3.5: another clock
 * controller, other presets; none of that is here.
 *
 * iris_hw=N says how far one boot goes (IRIS_HW_* in iris_private.h), each step reading back what it wrote:
 *   iris_hw=0         nothing: /dev/hakios-iris answers, decode declines
 *   iris_hw=-1        reads only
 *   iris_hw=1 .. 4    the bus; ... and the clocks; ... and the SMMU; ... and the firmware
 *   (no argument)     all of it, the first time a process asks whether the hardware is there
 */
#include "iris_private.h"

/* XNU's pmap: the memory type of a page of memory (osfmk/vm/pmap.h). */
extern void pmap_set_cache_attributes(ppnum_t pn, unsigned int cacheattr);
extern unsigned int pmap_cache_attributes(ppnum_t pn);

#define HAKIOS_MMIO_EXACT
#include "mmio.h"                       /* the registers: rd() and wr(), one plain "ldr"/"str" each */
#include "cmd_db.h"
#include "rpmh.h"
#include <vm/vm_kern_xnu.h>

extern void hakios_rpmh_lock(void);
extern void hakios_rpmh_unlock(void);

#define IRIS_MBN_META_MAX       0x4000u
#define IRIS_MBN_MAX_SEGS       32u

/* SMMU Stage-1 PTE flags (MAIR0 = 0xf404ff44: idx0=NC, idx1=WBWA, idx2=Device-nGnRE) */
#define IRIS_PTE_TABLE          3ULL
#define IRIS_PTE_ADDR_MASK      0x0000fffffffff000ULL
/* Native data DMA mappings clear IOMMU_PRIV and set AP_UNPRIV (bit 6). */
#define IRIS_PTE_NORMAL_NC      (3ULL | (1ULL << 6) | (0ULL << 2) | (3ULL << 8) | (1ULL << 10) | (1ULL << 11))
#define IRIS_PTE_NORMAL_WB      (3ULL | (1ULL << 6) | (1ULL << 2) | (3ULL << 8) | (1ULL << 10) | (1ULL << 11))
#define IRIS_PTE_DEVICE_XN      (3ULL | (2ULL << 2) | (1ULL << 10) | (1ULL << 11) | (3ULL << 53))

struct iris_mbn_seg {
	uint32_t file_off;
	uint32_t file_sz;
	uint64_t paddr;
	uint32_t mem_sz;
};

struct iris_mbn_image {
	uint32_t header_size;
	uint32_t hash_off;
	uint32_t hash_size;
	uint64_t min_paddr;
	uint32_t total_mem_size;
	uint32_t seg_count;
	struct iris_mbn_seg segs[IRIS_MBN_MAX_SEGS];
};

/* Register access for the protocol's file as well (iris_private.h's macros): each one plain "ldr"/"str" in a function
 * of its own, as the hypervisor's imitation of the SMMU wants it (board/mmio.h). */
uint32_t
iris_mmio_r32(vm_offset_t base, uint32_t off)
{
	return rd(base + off);
}

void
iris_mmio_w32(vm_offset_t base, uint32_t off, uint32_t value)
{
	wr(base + off, value);
}

void
iris_sleep_us(uint32_t us)
{
	/* (with interrupts off -- on the way back to the loader, the other cores stopped -- only a spin is allowed: board/time.h) */
	if (!ml_get_interrupts_enabled()) {
		uint64_t until;
		nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &until);
		until += mach_absolute_time();
		while (mach_absolute_time() < until) {
		}
		return;
	}
	delay_for_interval(us, NSEC_PER_USEC);
}

void
iris_cache_clean_inval(const void *addr, size_t len)
{
	uintptr_t cur = (uintptr_t)addr & ~63UL;
	uintptr_t end = ((uintptr_t)addr + len + 63UL) & ~63UL;

	__asm__ volatile("dsb sy" ::: "memory");
	for (; cur < end; cur += 64UL) {
		__asm__ volatile("dc civac, %0" :: "r"(cur) : "memory");
	}
	__asm__ volatile("dsb sy\nisb" ::: "memory");
}

static uint16_t
le16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t
le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	    ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t
le64(const uint8_t *p)
{
	return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32);
}

static bool
iris_mbn_parse(const uint8_t *data, size_t size, struct iris_mbn_image *img)
{
	uint64_t phoff = 0, max_end = 0;
	uint16_t ehsize = 0, phentsize = 0, phnum = 0;
	bool is64 = false, hash_found = false;

	if (data == NULL || img == NULL || size < 64 || memcmp(data, "\177ELF", 4) != 0 || data[5] != 1) {
		return false;
	}
	memset(img, 0, sizeof(*img));
	img->min_paddr = ~0ULL;

	if (data[4] == 1) {
		is64 = false;
		phoff = le32(data + 28);
		ehsize = le16(data + 40);
		phentsize = le16(data + 42);
		phnum = le16(data + 44);
		if (ehsize != 52 || phentsize != 32) {
			return false;
		}
	} else if (data[4] == 2) {
		is64 = true;
		phoff = le64(data + 32);
		ehsize = le16(data + 52);
		phentsize = le16(data + 54);
		phnum = le16(data + 56);
		if (ehsize != 64 || phentsize != 56) {
			return false;
		}
	} else {
		return false;
	}

	if (phnum < 2 || phnum > 64 || phoff < ehsize || phoff + (uint64_t)phnum * phentsize > size) {
		return false;
	}
	const uint8_t *ph0 = data + phoff;
	img->header_size = is64 ? (uint32_t)le64(ph0 + 32) : le32(ph0 + 16);
	if (img->header_size < phoff + (uint32_t)phnum * phentsize || img->header_size > size) {
		return false;
	}

	for (uint16_t i = 1; i < phnum; i++) {
		const uint8_t *ph = data + phoff + (size_t)i * phentsize;
		uint32_t type = le32(ph);
		uint32_t flags = is64 ? le32(ph + 4) : le32(ph + 24);
		uint64_t off = is64 ? le64(ph + 8) : le32(ph + 4);
		uint64_t paddr = is64 ? le64(ph + 24) : le32(ph + 12);
		uint64_t filesz = is64 ? le64(ph + 32) : le32(ph + 16);
		uint64_t memsz = is64 ? le64(ph + 40) : le32(ph + 20);

		if ((flags & 0x07000000u) == 0x02000000u) {
			if (hash_found || filesz == 0 || off + filesz > size) {
				return false;
			}
			img->hash_off = (uint32_t)off;
			img->hash_size = (uint32_t)filesz;
			hash_found = true;
			continue;
		}
		if (type != 1u || memsz == 0) {
			continue;
		}
		if (img->seg_count >= IRIS_MBN_MAX_SEGS || filesz > memsz ||
		    off + filesz > size || memsz > IRIS_VIDEO_MEM_SIZE) {
			return false;
		}
		struct iris_mbn_seg *s = &img->segs[img->seg_count++];
		s->file_off = (uint32_t)off;
		s->file_sz = (uint32_t)filesz;
		s->paddr = paddr;
		s->mem_sz = (uint32_t)memsz;
		if (paddr < img->min_paddr) {
			img->min_paddr = paddr;
		}
		if (paddr + memsz > max_end) {
			max_end = paddr + memsz;
		}
	}

	if (!hash_found || img->seg_count == 0 || (img->min_paddr & 0xfffULL) != 0 ||
	    img->header_size + img->hash_size > IRIS_MBN_META_MAX || max_end <= img->min_paddr) {
		return false;
	}
	uint64_t span = ((max_end + 0xfffULL) & ~0xfffULL) - img->min_paddr;
	if (span == 0 || span > IRIS_VIDEO_MEM_SIZE) {
		return false;
	}
	img->total_mem_size = (uint32_t)span;
	return true;
}

static const uint8_t *
iris_vfs_read_fw(const char *path, uint64_t *size_out)
{
	vfs_context_t ctx = vfs_context_current();
	vnode_t vp = NULLVP;
	struct vnode_attr va;
	uint8_t *buf = NULL;
	int resid = 0;

	if (vnode_open(path, FREAD, 0, 0, &vp, ctx) != 0) {
		return NULL;
	}
	VATTR_INIT(&va);
	VATTR_WANTED(&va, va_data_size);
	if (vnode_getattr(vp, &va, ctx) != 0 || va.va_data_size < 4096 || va.va_data_size > 8 * 1024 * 1024) {
		vnode_close(vp, FREAD, ctx);
		return NULL;
	}
	buf = kalloc_data((size_t)va.va_data_size, Z_WAITOK | Z_ZERO);
	if (buf == NULL) {
		vnode_close(vp, FREAD, ctx);
		return NULL;
	}
	if (vn_rdwr(UIO_READ, vp, (caddr_t)buf, (int)va.va_data_size, 0, UIO_SYSSPACE, 0,
	    vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx)) != 0 || resid != 0) {
		kfree_data(buf, (size_t)va.va_data_size);
		vnode_close(vp, FREAD, ctx);
		return NULL;
	}
	vnode_close(vp, FREAD, ctx);
	g_iris.fw_vfs_buf = buf;
	*size_out = va.va_data_size;
	return buf;
}

bool
iris_hw_probe_firmware(void)
{
	struct iris_mbn_image img;
	uint64_t sz = 0;
	int disk = 0;
	char path[64];
	const uint8_t *data;

	if (g_iris.fw_checked) {
		return g_iris.fw_present;
	}
	g_iris.fw_checked = true;

	/* the small image's /fw (hakios_image_file: before any file system), then the file systems' */
	data = hakios_image_file("fw", IRIS_FIRMWARE, &sz, &disk);
	if (data == NULL) {
		snprintf(path, sizeof(path), "/hakios/fw/%s", IRIS_FIRMWARE);
		data = iris_vfs_read_fw(path, &sz);
	}
	if (data == NULL) {
		snprintf(path, sizeof(path), "/private/var/firmware/%s", IRIS_FIRMWARE);
		data = iris_vfs_read_fw(path, &sz);
	}
	if (data == NULL || !iris_mbn_parse(data, (size_t)sz, &img)) {
		iris_say("%s is not here or not an image (sz=%llu)\n", IRIS_FIRMWARE, (unsigned long long)sz);
		return false;
	}
	g_iris.fw_data = data;
	g_iris.fw_size = (uint32_t)sz;
	g_iris.fw_present = true;
	iris_say("%s: %u bytes, %u segments covering %#x bytes\n", IRIS_FIRMWARE, g_iris.fw_size, img.seg_count,
	    img.total_mem_size);
	return true;
}

/* ---- SMMU Stage-1 3-level page table (39-bit IOVA, 4 KiB granule) ---------------------------- */

static vm_offset_t
iris_smmu_get_table(uint8_t level, uint32_t key, uint64_t *pa_out)
{
	for (uint32_t i = 0; i < g_iris.table_count; i++) {
		if (g_iris.tables[i].level == level && g_iris.tables[i].key == key) {
			*pa_out = g_iris.tables[i].pa;
			return g_iris.tables[i].kva;
		}
	}
	if (g_iris.table_count >= IRIS_SMMU_MAX_TABLES) {
		return 0;
	}
	vm_offset_t kva = 0;
	if (kmem_alloc(kernel_map, &kva, PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_BSD) != KERN_SUCCESS) {
		return 0;
	}
	uint64_t pa = kvtophys(kva);
	if (pa == 0 || (pa & 0xfffULL) != 0 || (pa & ~IRIS_PTE_ADDR_MASK) != 0) {
		kmem_free(kernel_map, kva, PAGE_SIZE);
		return 0;
	}
	iris_cache_clean_inval((const void *)kva, 4096u);
	struct iris_smmu_table *t = &g_iris.tables[g_iris.table_count++];
	t->kva = kva;
	t->pa = pa;
	t->key = key;
	t->level = level;
	*pa_out = pa;
	return kva;
}

static bool
iris_smmu_tlb_sync(void)
{
	if (!g_iris.smmu_ready || g_iris.smmu == 0) {
		return false;
	}
	uint32_t cb_off = (g_iris.smmu_pages + g_iris.smmu_cb) * g_iris.smmu_page;
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TLBIASID, g_iris.smmu_cb);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TLBSYNC, 0);
	for (uint32_t i = 0; i < 2000u; i++) {
		if ((mmio_r32(g_iris.smmu, cb_off + IRIS_CB_TLBSTATUS) & 1u) == 0) {
			return true;
		}
		iris_sleep_us(2);
	}
	return false;
}

static bool
iris_smmu_map_page(uint32_t iova, uint64_t pa, uint64_t attrs)
{
	uint64_t root_pa = 0, l2_pa = 0, l3_pa = 0;

	if ((pa & 0xfffULL) != 0 || (pa & ~IRIS_PTE_ADDR_MASK) != 0) {
		return false;
	}
	vm_offset_t l1 = iris_smmu_get_table(0, 0, &root_pa);
	if (l1 == 0) {
		return false;
	}
	uint32_t idx1 = (iova >> 30) & 0x1ffu;
	uint32_t idx2 = (iova >> 21) & 0x1ffu;
	uint32_t idx3 = (iova >> 12) & 0x1ffu;

	vm_offset_t l2 = iris_smmu_get_table(1, idx1, &l2_pa);
	vm_offset_t l3 = iris_smmu_get_table(2, (idx1 << 9) | idx2, &l3_pa);
	if (l2 == 0 || l3 == 0) {
		return false;
	}

	uint64_t *p1 = (uint64_t *)l1;
	uint64_t *p2 = (uint64_t *)l2;
	uint64_t *p3 = (uint64_t *)l3;
	if (p1[idx1] == 0) {
		p1[idx1] = (l2_pa & IRIS_PTE_ADDR_MASK) | IRIS_PTE_TABLE;
		iris_cache_clean_inval(&p1[idx1], sizeof(uint64_t));
	}
	if (p2[idx2] == 0) {
		p2[idx2] = (l3_pa & IRIS_PTE_ADDR_MASK) | IRIS_PTE_TABLE;
		iris_cache_clean_inval(&p2[idx2], sizeof(uint64_t));
	}
	p3[idx3] = (pa & IRIS_PTE_ADDR_MASK) | attrs;
	iris_cache_clean_inval(&p3[idx3], sizeof(uint64_t));
	return true;
}

static bool
iris_smmu_unmap_range(uint32_t iova, uint32_t size)
{
	for (uint32_t off = 0; off < size; off += 4096u) {
		uint32_t va = iova + off;
		uint32_t key2 = (((va >> 30) & 0x1ffu) << 9) | ((va >> 21) & 0x1ffu);
		uint32_t idx3 = (va >> 12) & 0x1ffu;
		for (uint32_t i = 0; i < g_iris.table_count; i++) {
			if (g_iris.tables[i].level == 2 && g_iris.tables[i].key == key2) {
				uint64_t *p3 = (uint64_t *)g_iris.tables[i].kva;
				p3[idx3] = 0;
				iris_cache_clean_inval(&p3[idx3], sizeof(uint64_t));
				break;
			}
		}
	}
	return iris_smmu_tlb_sync();
}

bool
iris_dma_alloc_map(struct iris_dma_buf *buf, uint32_t iova, uint32_t size, bool cached)
{
	uint32_t aligned = (size + (uint32_t)PAGE_MASK) & ~(uint32_t)PAGE_MASK;
	vm_offset_t kva = 0;

	memset(buf, 0, sizeof(*buf));
	if (aligned == 0 || kmem_alloc(kernel_map, &kva, aligned, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_BSD) != KERN_SUCCESS) {
		return false;
	}
	iris_cache_clean_inval((const void *)kva, aligned);
	buf->kva = kva;
	buf->iova = iova;
	buf->size = aligned;

	uint64_t attrs = cached ? IRIS_PTE_NORMAL_WB : IRIS_PTE_NORMAL_NC;
	for (uint32_t off = 0; off < aligned; off += 4096u) {
		/* (the SMMU's pages are 4 KiB and the kernel's 16: a page of the kernel's is asked for its address once, at its
		 * start, and the place in it added -- whether kvtophys() keeps a place in a page or gives the page's start) */
		uint64_t pa = kvtophys(kva + (off & ~(uint32_t)PAGE_MASK)) + (off & (uint32_t)PAGE_MASK);
		if (!iris_smmu_map_page(iova + off, pa, attrs)) {
			if (iris_smmu_unmap_range(iova, off)) {
				kmem_free(kernel_map, kva, aligned);
				memset(buf, 0, sizeof(*buf));
			}
			return false;
		}
	}
	return iris_smmu_tlb_sync();
}

bool
iris_dma_free_unmap(struct iris_dma_buf *buf)
{
	if (buf == NULL || buf->kva == 0 || buf->size == 0) {
		return true;
	}
	if (!iris_smmu_unmap_range(buf->iova, buf->size)) {
		return false;
	}
	kmem_free(kernel_map, buf->kva, buf->size);
	memset(buf, 0, sizeof(*buf));
	return true;
}

/* what the SMMU says of itself and of what is set up in it (reads only) */
static void
iris_show_smmu(uint32_t idr0, uint32_t idr1, uint32_t page, uint32_t pages, uint32_t streams, uint32_t banks)
{
	uint32_t taken = 0;

	iris_say("apps-smmu %#llx: idr0 %#x idr1 %#x: %u stream match registers, %u contexts, %u pages of %#x before the contexts'\n",
	    (unsigned long long)IRIS_APPS_SMMU_PHYS, idr0, idr1, streams, banks, pages, page);
	for (uint32_t i = 0; i < streams && i < 256u; i++) {
		uint32_t smr = mmio_r32(g_iris.smmu, IRIS_SMMU_SMR(i));
		if ((smr & (1u << 31)) != 0) {
			iris_say("apps-smmu: match register %u: stream %#x mask %#x -> %#x\n", i, smr & 0x7fffu, smr >> 16 & 0x7fffu,
			    mmio_r32(g_iris.smmu, IRIS_SMMU_S2CR(i)));
		}
	}
	for (uint32_t cb = 0; cb < banks && cb < 128u && (pages + cb + 1u) * page <= IRIS_APPS_SMMU_SIZE; cb++) {
		uint32_t cbar = mmio_r32(g_iris.smmu, page + IRIS_SMMU_GR1_CBAR(cb));
		uint32_t sctlr = mmio_r32(g_iris.smmu, (pages + cb) * page + IRIS_CB_SCTLR);
		if (cbar == 0 && sctlr == 0) {
			continue;
		}
		taken++;
		iris_say("apps-smmu: context %u: cbar %#x sctlr %#x\n", cb, cbar, sctlr);
	}
	iris_say("apps-smmu: %u of the contexts have something in them\n", taken);
}

static bool
iris_smmu_setup(void)
{
	if (g_iris.smmu_ready) {
		return true;
	}
	if (g_iris.smmu == 0) {
		g_iris.smmu = ml_io_map(IRIS_APPS_SMMU_PHYS, IRIS_APPS_SMMU_SIZE);
		if (g_iris.smmu == 0) {
			return false;
		}
	}

	uint32_t idr0 = mmio_r32(g_iris.smmu, IRIS_SMMU_IDR0);
	uint32_t idr1 = mmio_r32(g_iris.smmu, IRIS_SMMU_IDR1);
	if (idr0 == ~0u || idr1 == ~0u) {
		return false;
	}
	uint32_t page = (idr1 >> 31) ? 0x10000u : 0x1000u;
	uint32_t pages = 2u << ((idr1 >> 28) & 7u);
	uint32_t streams = idr0 & 0xffu;
	uint32_t banks = idr1 & 0xffu;
	if (banks < 4 || streams < 8 || (pages + 1u) * page > IRIS_APPS_SMMU_SIZE) {
		iris_say("apps-smmu: not what this driver is written for (%u stream match registers, %u contexts, %u pages of %#x)\n",
		    streams, banks, pages, page);
		return false;
	}
	g_iris.smmu_page = page;
	g_iris.smmu_pages = pages;

	/* Locate existing or free SMR slots for SID 0x1940 and 0x1947. */
	int smr_non_pix = -1, smr_pix = -1;
	uint64_t used_cbs[2] = { 0, 0 };
	for (uint32_t i = 0; i < streams; i++) {
		uint32_t smr = mmio_r32(g_iris.smmu, IRIS_SMMU_SMR(i));
		uint32_t s2cr = mmio_r32(g_iris.smmu, IRIS_SMMU_S2CR(i));
		if ((smr & (1u << 31)) != 0) {
			uint32_t sid = smr & 0x7fffu;
			if (sid == IRIS_SID_NON_PIXEL) {
				smr_non_pix = (int)i;
			} else if (sid == IRIS_SID_PIXEL) {
				smr_pix = (int)i;
			} else {
				uint32_t cb_idx = s2cr & 0x7fu;
				used_cbs[cb_idx >> 6] |= (1ULL << (cb_idx & 63u));
			}
		}
	}
	/* (free ones from above: the drivers that take a stream through this SMMU as the system starts -- the Wi-Fi's, the
	 * sound's -- take the first free ones from below) */
	for (uint32_t i = streams; i-- > 0 && (smr_non_pix < 0 || smr_pix < 0);) {
		if ((mmio_r32(g_iris.smmu, IRIS_SMMU_SMR(i)) & (1u << 31)) != 0) {
			continue;
		}
		if (smr_pix < 0 && (int)i != smr_non_pix) {
			smr_pix = (int)i;
		} else if (smr_non_pix < 0) {
			smr_non_pix = (int)i;
		}
	}
	if (smr_non_pix < 0 || smr_pix < 0) {
		iris_say("no free apps-smmu SMR slots for 0x1940/0x1947\n");
		return false;
	}

	/*
	 * Pick an HLOS-usable Stage-1 context bank searching downward from banks - 2
	 * (banks - 1 is the shared bypass bank). A context another stream is sent through (by a valid SMR), one that is
	 * switched on, or one set up for two stages of translation, is somebody's and is left alone; each is read
	 * before anything is written to it.
	 */
	uint32_t gr1_off = page;
	uint32_t cbar_s1 = (1u << 16) | (0xfu << 12) | (3u << 8);
	int chosen_cb = -1;
	for (uint32_t idx = banks - 1u; idx > 1u && chosen_cb < 0; idx--) {
		uint32_t cb = idx - 1u;
		if (cb >= 128u || (pages + cb + 1u) * page > IRIS_APPS_SMMU_SIZE ||
		    (used_cbs[cb >> 6] & (1ULL << (cb & 63u))) != 0) {
			continue;
		}
		uint32_t old_cbar = mmio_r32(g_iris.smmu, gr1_off + IRIS_SMMU_GR1_CBAR(cb));
		if ((old_cbar & 0x30000u) == 0x30000u) {
			continue;
		}
		uint32_t cb_off = (pages + cb) * page;
		/* SCTLR.M enables translation; other fields can be UNKNOWN after reset. */
		if ((mmio_r32(g_iris.smmu, cb_off + IRIS_CB_SCTLR) & 1u) != 0) {
			continue;
		}
		mmio_w32(g_iris.smmu, gr1_off + IRIS_SMMU_GR1_CBAR(cb), cbar_s1);
		if ((mmio_r32(g_iris.smmu, gr1_off + IRIS_SMMU_GR1_CBAR(cb)) & 0x30000u) != 0x10000u) {
			iris_say("apps-smmu context %u would not take the Stage-1 kind (cbar %#x)\n", cb,
			    mmio_r32(g_iris.smmu, gr1_off + IRIS_SMMU_GR1_CBAR(cb)));
			continue;
		}
		chosen_cb = (int)cb;
	}
	if (chosen_cb < 0) {
		iris_say("no free apps-smmu context bank for the decoder\n");
		return false;
	}

	uint64_t root_pa = 0;
	if (iris_smmu_get_table(0, 0, &root_pa) == 0) {
		return false;
	}
	if (!iris_smmu_map_page(IRIS_IOVA_DEV_QTIMER, IRIS_PHYS_DEV_QTIMER, IRIS_PTE_DEVICE_XN)) {
		return false;
	}

	uint32_t cb = (uint32_t)chosen_cb;
	uint32_t cb_off = (pages + cb) * page;
	uint32_t s2cr_fault = (2u << 16) | (3u << 8);
	uint32_t smr0_val = (1u << 31) | IRIS_SID_NON_PIXEL;
	uint32_t smr1_val = (1u << 31) | IRIS_SID_PIXEL;

	/* Return can interrupt setup before smmu_ready becomes true. */
	g_iris.smmu_cb = cb;
	g_iris.smmu_smr_non_pix = (uint32_t)smr_non_pix;
	g_iris.smmu_smr_pix = (uint32_t)smr_pix;
	g_iris.smmu_owned = true;
	__asm__ volatile("dsb sy" ::: "memory");

	mmio_w32(g_iris.smmu, IRIS_SMMU_S2CR((uint32_t)smr_non_pix), s2cr_fault);
	mmio_w32(g_iris.smmu, IRIS_SMMU_SMR((uint32_t)smr_non_pix), smr0_val);
	mmio_w32(g_iris.smmu, IRIS_SMMU_S2CR((uint32_t)smr_pix), s2cr_fault);
	mmio_w32(g_iris.smmu, IRIS_SMMU_SMR((uint32_t)smr_pix), smr1_val);
	if (mmio_r32(g_iris.smmu, IRIS_SMMU_SMR((uint32_t)smr_non_pix)) != smr0_val ||
	    mmio_r32(g_iris.smmu, IRIS_SMMU_SMR((uint32_t)smr_pix)) != smr1_val) {
		iris_say("apps-smmu rejected SID 0x1940/0x1947 SMR programming\n");
		return false;
	}

	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_SCTLR, 0u);
	mmio_w32(g_iris.smmu, gr1_off + IRIS_SMMU_GR1_CBA2R(cb), 1u);
	mmio_w32(g_iris.smmu, gr1_off + IRIS_SMMU_GR1_CBAR(cb), cbar_s1);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TCR2, 0x00038011u);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TCR, 0x00803519u);
	uint64_t ttbr0 = (root_pa & IRIS_PTE_ADDR_MASK) | ((uint64_t)cb << 48);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TTBR0, (uint32_t)ttbr0);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TTBR0 + 4u, (uint32_t)(ttbr0 >> 32));
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TTBR1, 0u);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TTBR1 + 4u, 0u);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_MAIR0, 0xf404ff44u);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_MAIR1, 0u);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_FSR, 0xc00001feu);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TLBIASID, cb);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TLBSYNC, 0);
	bool synchronized = false;
	for (uint32_t i = 0; i < 2000u; i++) {
		if ((mmio_r32(g_iris.smmu, cb_off + IRIS_CB_TLBSTATUS) & 1u) == 0) {
			synchronized = true;
			break;
		}
		iris_sleep_us(2);
	}
	if (!synchronized) {
		return false;
	}
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_SCTLR, 0x27u);

	uint32_t s2cr_val = (3u << 8) | cb;
	mmio_w32(g_iris.smmu, IRIS_SMMU_S2CR((uint32_t)smr_non_pix), s2cr_val);
	mmio_w32(g_iris.smmu, IRIS_SMMU_S2CR((uint32_t)smr_pix), s2cr_val);

	g_iris.smmu_ready = true;
	if (!iris_smmu_tlb_sync()) {
		g_iris.smmu_ready = false;
		return false;
	}
	iris_say("apps-smmu context %u armed for SID 0x1940 (match register %d) and 0x1947 (match register %d), with tables of ours (root %#llx)\n",
	    cb, smr_non_pix, smr_pix, (unsigned long long)root_pa);
	return true;
}

static bool
iris_smmu_return_quiesce(void)
{
	if (!g_iris.smmu_owned) {
		return true;
	}
	uint32_t page = g_iris.smmu_page;
	uint32_t cb = g_iris.smmu_cb;
	uint32_t non_pixel = g_iris.smmu_smr_non_pix;
	uint32_t pixel = g_iris.smmu_smr_pix;
	if (g_iris.smmu == 0 || (page != 0x1000u && page != 0x10000u) ||
	    cb >= 128u || non_pixel >= 256u || pixel >= 256u || non_pixel == pixel ||
	    ((uint64_t)g_iris.smmu_pages + cb + 1u) * page > IRIS_APPS_SMMU_SIZE) {
		return false;
	}
	uint32_t smr_non_pixel = (1u << 31) | IRIS_SID_NON_PIXEL;
	uint32_t smr_pixel = (1u << 31) | IRIS_SID_PIXEL;
	uint32_t old_non_pixel = mmio_r32(g_iris.smmu, IRIS_SMMU_SMR(non_pixel));
	uint32_t old_pixel = mmio_r32(g_iris.smmu, IRIS_SMMU_SMR(pixel));
	if (((old_non_pixel & (1u << 31)) != 0 && old_non_pixel != smr_non_pixel) ||
	    ((old_pixel & (1u << 31)) != 0 && old_pixel != smr_pixel)) {
		return false;
	}
	/* Keep valid SID matches in FAULT mode; invalidating SMR can select bypass. */
	uint32_t fault = (2u << 16) | (3u << 8);
	mmio_w32(g_iris.smmu, IRIS_SMMU_S2CR(non_pixel), fault);
	mmio_w32(g_iris.smmu, IRIS_SMMU_SMR(non_pixel), smr_non_pixel);
	mmio_w32(g_iris.smmu, IRIS_SMMU_S2CR(pixel), fault);
	mmio_w32(g_iris.smmu, IRIS_SMMU_SMR(pixel), smr_pixel);
	if (mmio_r32(g_iris.smmu, IRIS_SMMU_S2CR(non_pixel)) != fault ||
	    mmio_r32(g_iris.smmu, IRIS_SMMU_SMR(non_pixel)) != smr_non_pixel ||
	    mmio_r32(g_iris.smmu, IRIS_SMMU_S2CR(pixel)) != fault ||
	    mmio_r32(g_iris.smmu, IRIS_SMMU_SMR(pixel)) != smr_pixel) {
		return false;
	}
	uint32_t cb_off = (g_iris.smmu_pages + cb) * page;
	uint32_t sctlr = mmio_r32(g_iris.smmu, cb_off + IRIS_CB_SCTLR);
	if (sctlr == UINT32_MAX) {
		return false;
	}
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_SCTLR, sctlr & ~1u);
	uint32_t disabled = mmio_r32(g_iris.smmu, cb_off + IRIS_CB_SCTLR);
	if (disabled == UINT32_MAX || (disabled & 1u) != 0) {
		return false;
	}
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TLBIASID, cb);
	mmio_w32(g_iris.smmu, cb_off + IRIS_CB_TLBSYNC, 0);
	for (uint32_t i = 0; i < 2000; i++) {
		if ((mmio_r32(g_iris.smmu, cb_off + IRIS_CB_TLBSTATUS) & 1u) == 0) {
			g_iris.smmu_ready = false;
			g_iris.smmu_owned = false;
			return true;
		}
		iris_sleep_us(2);
	}
	return false;
}

/* ---- RPMh, the clock controllers, the domains ------------------------------------------------------------------ */

/*
 * The video block's two rails, asked for of RPMh by level ("mmcx.lvl", "mxc.lvl": the tablet's tree, pm_v8_s6_level
 * and pm_v6c_s6_level, which the stock software holds at 0x180 from its own boot on -- qcom,init-voltage-level, and a
 * proxy vote at the same). A rail is an ARC resource: what is written for it is the place of the level in RPMh's list for
 * it (board/cmd_db.h), through the sequencer's first slot set (board/rpmh.h), as the GPU's rails are written (adreno7.c).
 * Level 0 gives the votes back.
 */
#define IRIS_RAIL_LEVEL             0x180u
#define IRIS_RAIL_MOST              2u

static bool
iris_rails(uint32_t level, bool leaving)
{
	static const char *const names[IRIS_RAIL_MOST] = { "mmcx.lvl", "mxc.lvl" };
	static const struct cmd_db_header *cmd_db;
	static vm_offset_t sequencer;
	uint32_t size = hakios_board()->rpmh.cmd_db_size;
	const char *problem;

	if (cmd_db == NULL) {
		/* (mapped once and kept: on the way back to the loader nothing may be left to find) */
		cmd_db = (const struct cmd_db_header *)ml_io_map_wcomb(hakios_board()->rpmh.cmd_db, size);     /* memory, not registers */
		sequencer = ml_io_map(hakios_board()->rpmh.rsc, 0x10000);
	}
	if (cmd_db == NULL || sequencer == 0 || !hakios_cmd_db_valid(cmd_db)) {
		iris_say("RPMh: the SoC file does not say where the command database and the sequencer are\n");
		return false;
	}
	for (uint32_t r = 0; r < IRIS_RAIL_MOST; r++) {
		uint16_t levels[16];
		unsigned count = 0, position = 0;
		uint32_t address = hakios_cmd_db_levels(cmd_db, size, names[r], levels, 16, &count);

		if (level != 0) {
			for (position = 0; position < count && levels[position] < level; position++) {
			}
			if (position >= count || levels[position] < level) {
				iris_say("RPMh: no level %#x for %s (it has %u levels)\n", level, names[r], count);
				return false;
			}
		}
		if (address == 0) {
			iris_say("RPMh: no resource %s in the command database\n", names[r]);
			return false;
		}
		g_iris.rails_address[r] = address;
		g_iris.rails_at[r] = (uint32_t)position;
	}
	if (!leaving) {
		iris_say("about to ask RPMh for %s (%#x) = %u and %s (%#x) = %u\n", names[0], g_iris.rails_address[0],
		    g_iris.rails_at[0], names[1], g_iris.rails_address[1], g_iris.rails_at[1]);
		hakios_rpmh_lock();                        /* (the slot set is one for all its users: board/rpmh.h) */
	}
	problem = hakios_rpmh_send_rsc(sequencer, hakios_board()->rpmh.tcs_offset, g_iris.rails_address, g_iris.rails_at,
	    IRIS_RAIL_MOST);
	if (!leaving) {
		hakios_rpmh_unlock();
	}
	if (problem != NULL) {
		iris_say("RPMh has not done it: %s\n", problem);
		return false;
	}
	g_iris.rails_voted = level != 0;
	iris_say("RPMh says done: %s\n", level != 0 ? "the rails are voted for" : "the votes are given back");
	return true;
}

/* A branch clock switched on: its enable bit, and where the hardware says so, the wait for it to run (clk-branch.c). */
static bool
iris_branch_on(vm_offset_t base, uint32_t cbcr, bool wait, const char *what)
{
	uint32_t before = mmio_r32(base, cbcr);

	mmio_w32(base, cbcr, before | CBCR_ENABLE);
	if (wait) {
		for (uint32_t i = 0; i < 20000u; i++) {
			uint32_t v = mmio_r32(base, cbcr);
			if ((v & CBCR_OFF) == 0 || (v & CBCR_FSM) == CBCR_FSM_ON) {
				break;
			}
			iris_sleep_us(5);
		}
	}
	uint32_t after = mmio_r32(base, cbcr);
	bool on = !wait || (after & CBCR_OFF) == 0 || (after & CBCR_FSM) == CBCR_FSM_ON;
	iris_say("%s: %#x -> %#x%s\n", what, before, after, on ? "" : " (STILL OFF)");
	return on;
}

static void
iris_branch_off(vm_offset_t base, uint32_t cbcr, const char *what)
{
	uint32_t before = mmio_r32(base, cbcr);

	mmio_w32(base, cbcr, before & ~CBCR_ENABLE);
	iris_say("%s: %#x -> %#x\n", what, before, mmio_r32(base, cbcr));
}

/* One of the two domains on, as gdsc_init() and gdsc_enable() do it: the timers written, not collapsed, its status
 * waited for, and its flip-flops kept while it is collapsed (RETAIN_FF_ENABLE). */
static bool
iris_gdsc_on(vm_offset_t vidcc, uint32_t gdscr, const char *name)
{
	uint32_t v = mmio_r32(vidcc, gdscr), cfg = mmio_r32(vidcc, gdscr + VIDCC_CFG_GDSCR_OFFSET);

	if (v == UINT32_MAX || cfg == UINT32_MAX) {
		iris_say("GDSC %s (+%#x): nothing answers (gdscr %#x cfg %#x)\n", name, gdscr, v, cfg);
		return false;
	}
	bool was_on = (cfg & GDSC_POWER_UP_COMPLETE) != 0 && (v & GDSC_SW_COLLAPSE) == 0;
	if (!was_on || (v & (GDSC_SW_COLLAPSE | GDSC_HW_CONTROL | GDSC_SW_OVERRIDE | GDSC_TIMERS_MASK)) != GDSC_TIMERS) {
		mmio_w32(vidcc, gdscr, (v & ~(GDSC_SW_COLLAPSE | GDSC_HW_CONTROL | GDSC_SW_OVERRIDE | GDSC_TIMERS_MASK)) | GDSC_TIMERS);
	}
	uint32_t i;
	for (i = 0; i < 10000u; i++) {             /* (Linux's gdsc_poll_status(): two milliseconds; a hundred here) */
		cfg = mmio_r32(vidcc, gdscr + VIDCC_CFG_GDSCR_OFFSET);
		v = mmio_r32(vidcc, gdscr);
		if ((cfg & GDSC_POWER_UP_COMPLETE) != 0 && (v & GDSC_SW_COLLAPSE) == 0) {
			break;
		}
		iris_sleep_us(10);
	}
	if (i >= 10000u) {
		iris_say("GDSC %s (+%#x) DID NOT COME UP in %u us (gdscr %#x cfg %#x); the clock controller: core branch %#x, controller"
		    " branch %#x, source cmd %#x cfg %#x, PLL0 mode %#x; the other domain: gdscr %#x cfg %#x\n", name, gdscr, i * 10u, v, cfg,
		    mmio_r32(vidcc, VIDCC_MVS0C_CBCR), mmio_r32(vidcc, VIDCC_MVS0_CBCR), mmio_r32(vidcc, VIDCC_MVS0_CMD_RCGR),
		    mmio_r32(vidcc, VIDCC_MVS0_CFG_RCGR), mmio_r32(vidcc, VIDCC_PLL0_MODE),
		    mmio_r32(vidcc, (gdscr == VIDCC_MVS0C_GDSCR) ? VIDCC_MVS0_GDSCR : VIDCC_MVS0C_GDSCR),
		    mmio_r32(vidcc, (gdscr == VIDCC_MVS0C_GDSCR) ? VIDCC_MVS0_GDSCR + 4 : VIDCC_MVS0C_GDSCR + 4));
		return false;
	}
	/* (the wait gdsc_enable() has between the domain and the memories, then the flip-flops are kept: RETAIN_FF_ENABLE
	 * is a bit of the GDSCR itself -- gdsc_retain_ff_on() writes sc->gdscr --; both domains had it as they were found) */
	iris_sleep_us(1);
	v = mmio_r32(vidcc, gdscr);
	if ((v & GDSC_RETAIN_FF_ENABLE) == 0) {
		mmio_w32(vidcc, gdscr, v | GDSC_RETAIN_FF_ENABLE);
	}
	iris_say("GDSC %s (+%#x) is up: gdscr %#x cfg %#x (%s)\n", name, gdscr, mmio_r32(vidcc, gdscr),
	    mmio_r32(vidcc, gdscr + VIDCC_CFG_GDSCR_OFFSET), was_on ? "it was up already" : "it was off");
	return true;
}

static bool
iris_gdsc_off(vm_offset_t vidcc, uint32_t gdscr, const char *name)
{
	uint32_t v = mmio_r32(vidcc, gdscr);

	if (v == UINT32_MAX) {
		return false;
	}
	if ((v & GDSC_SW_COLLAPSE) == 0) {
		mmio_w32(vidcc, gdscr, (v & ~(GDSC_HW_CONTROL | GDSC_SW_OVERRIDE)) | GDSC_SW_COLLAPSE);
	}
	uint32_t i;
	for (i = 0; i < 2000u; i++) {
		if ((mmio_r32(vidcc, gdscr + VIDCC_CFG_GDSCR_OFFSET) & GDSC_POWER_DOWN_COMPLETE) != 0) {
			break;
		}
		iris_sleep_us(10);
	}
	iris_say("GDSC %s (+%#x) is %s (gdscr %#x)\n", name, gdscr, i < 2000u ? "off" : "NOT CONFIRMED OFF", mmio_r32(vidcc, gdscr));
	return i < 2000u;
}

static bool
iris_pll_is_on(void)
{
	return (mmio_r32(g_iris.vidcc, VIDCC_PLL0_OPMODE) & PLL_RUN) != 0 &&
	    (mmio_r32(g_iris.vidcc, VIDCC_PLL0_MODE) & PLL_OUTCTRL) != 0;
}

/* alpha_pll_lucid_evo_enable(): out of reset, running, locked, its outputs on. */
static bool
iris_pll_run(void)
{
	vm_offset_t vc = g_iris.vidcc;
	uint32_t mode = mmio_r32(vc, VIDCC_PLL0_MODE);

	if ((mmio_r32(vc, VIDCC_PLL0_USER_CTL) & (1u << 25)) != 0) {
		/* (the FSM's vote mode, which this controller does not use: said and not written) */
		iris_say("PLL0 is in the FSM's vote mode: not this driver's\n");
		return false;
	}
	if (iris_pll_is_on()) {
		return true;
	}
	mmio_w32(vc, VIDCC_PLL0_MODE, mmio_r32(vc, VIDCC_PLL0_MODE) | PLL_RESET_N);
	mmio_w32(vc, VIDCC_PLL0_OPMODE, PLL_RUN);
	uint32_t i;
	for (i = 0; i < 20000u; i++) {
		mode = mmio_r32(vc, VIDCC_PLL0_MODE);
		if ((mode & PLL_LOCK_DET) != 0) {
			break;
		}
		iris_sleep_us(5);
	}
	if (i >= 20000u) {
		iris_say("PLL0 DID NOT LOCK (mode %#x)\n", mode);
		return false;
	}
	mmio_w32(vc, VIDCC_PLL0_USER_CTL, mmio_r32(vc, VIDCC_PLL0_USER_CTL) | PLL_OUT_MASK);
	mmio_w32(vc, VIDCC_PLL0_MODE, mmio_r32(vc, VIDCC_PLL0_MODE) | PLL_OUTCTRL);
	return true;
}

/* alpha_pll_lucid_evo_disable(): the outputs off, STANDBY. */
static void
iris_pll_standby(void)
{
	vm_offset_t vc = g_iris.vidcc;

	mmio_w32(vc, VIDCC_PLL0_MODE, mmio_r32(vc, VIDCC_PLL0_MODE) & ~PLL_OUTCTRL);
	mmio_w32(vc, VIDCC_PLL0_USER_CTL, mmio_r32(vc, VIDCC_PLL0_USER_CTL) & ~PLL_OUT_MASK);
	mmio_w32(vc, VIDCC_PLL0_OPMODE, 0);
}

/*
 * PLL0 at the decoder's highest operating point: clk_lucid_ole_pll_configure() if the boot chain left it off, its
 * calibration once (alpha_pll_lucid_evo_prepare()), L and alpha (__alpha_pll_trion_set_rate()), and on.
 */
static bool
iris_pll0_on(void)
{
	vm_offset_t vc = g_iris.vidcc;
	uint32_t mode = mmio_r32(vc, VIDCC_PLL0_MODE), lval;

	g_iris.pll_was_off = !iris_pll_is_on();
	if (g_iris.pll_was_off) {
		/* (a value of zero is not written: clk_alpha_pll_write_config()) */
		mmio_w32(vc, VIDCC_PLL0_L_VAL, (uint32_t)VIDCC_PLL0_CAL << 24 | (uint32_t)VIDCC_PLL0_CAL << 16);
		mmio_w32(vc, VIDCC_PLL0_CONFIG_CTL, VIDCC_PLL0_CONFIG_CTL_VAL);
		mmio_w32(vc, VIDCC_PLL0_CONFIG_CTL_U, VIDCC_PLL0_CONFIG_CTL_U_VAL);
		mmio_w32(vc, VIDCC_PLL0_CONFIG_CTL_U1, VIDCC_PLL0_CONFIG_CTL_U1_VAL);
		mmio_w32(vc, VIDCC_PLL0_USER_CTL_U, VIDCC_PLL0_USER_CTL_U_VAL);
		mmio_w32(vc, VIDCC_PLL0_TEST_CTL_U, VIDCC_PLL0_TEST_CTL_U_VAL);
		mmio_w32(vc, VIDCC_PLL0_TEST_CTL_U1, VIDCC_PLL0_TEST_CTL_U1_VAL);
		mmio_w32(vc, VIDCC_PLL0_TEST_CTL_U2, VIDCC_PLL0_TEST_CTL_U2_VAL);
		/* the outputs off, STANDBY, and out of reset */
		mmio_w32(vc, VIDCC_PLL0_MODE, mode & ~PLL_OUTCTRL);
		mmio_w32(vc, VIDCC_PLL0_OPMODE, 0);
		mode = (mode & ~PLL_OUTCTRL) | PLL_RESET_N;
		mmio_w32(vc, VIDCC_PLL0_MODE, mode);
		iris_say("PLL0 configured (it was off): mode %#x l %#x config %#x/%#x/%#x\n", mode, mmio_r32(vc, VIDCC_PLL0_L_VAL),
		    mmio_r32(vc, VIDCC_PLL0_CONFIG_CTL), mmio_r32(vc, VIDCC_PLL0_CONFIG_CTL_U), mmio_r32(vc, VIDCC_PLL0_CONFIG_CTL_U1));
	}
	/* the operating point: L and alpha; what latches them is the way out of reset, or an update of a running PLL */
	lval = mmio_r32(vc, VIDCC_PLL0_L_VAL);
	mmio_w32(vc, VIDCC_PLL0_L_VAL, (lval & ~0xffffu) | IRIS_PLL0_L);
	mmio_w32(vc, VIDCC_PLL0_ALPHA_VAL, IRIS_PLL0_ALPHA);
	mode = mmio_r32(vc, VIDCC_PLL0_MODE);
	if ((mode & PLL_RESET_N) != 0) {
		mmio_w32(vc, VIDCC_PLL0_MODE, mode | PLL_LATCH_INPUT);
		iris_sleep_us(1);
		mode = mmio_r32(vc, VIDCC_PLL0_MODE);
		if ((mode & PLL_ACK_LATCH) == 0) {
			iris_say("PLL0 did not acknowledge its latch (mode %#x): its output may be unstable\n", mode);
		}
		mmio_w32(vc, VIDCC_PLL0_MODE, mode & ~PLL_LATCH_INPUT);
		mmio_w32(vc, VIDCC_PLL0_MODE, mmio_r32(vc, VIDCC_PLL0_MODE) | PLL_UPDATE);
		for (uint32_t i = 0; i < 10000u && (mmio_r32(vc, VIDCC_PLL0_MODE) & PLL_UPDATE) != 0; i++) {
			iris_sleep_us(1);
		}
	}
	/* the calibration: once, if it has not been done (alpha_pll_lucid_evo_prepare(): switched on and off again) */
	if ((mmio_r32(vc, VIDCC_PLL0_MODE) & PLL_PCAL_NOT_DONE) != 0 && !iris_pll_is_on()) {
		iris_say("PLL0 is calibrated, once (PCAL_NOT_DONE)\n");
		if (!iris_pll_run()) {
			return false;
		}
		iris_pll_standby();
	}
	if (!iris_pll_run()) {
		return false;
	}
	uint64_t hz = (uint64_t)(mmio_r32(vc, VIDCC_PLL0_L_VAL) & 0xffffu) * VIDCC_PLL0_XO_HZ +
	    (uint64_t)mmio_r32(vc, VIDCC_PLL0_ALPHA_VAL) * VIDCC_PLL0_XO_HZ / 65536u;
	iris_say("PLL0 is on: mode %#x opmode %#x l %#x alpha %#x user %#x/%#x: %u kHz\n", mmio_r32(vc, VIDCC_PLL0_MODE),
	    mmio_r32(vc, VIDCC_PLL0_OPMODE), mmio_r32(vc, VIDCC_PLL0_L_VAL), mmio_r32(vc, VIDCC_PLL0_ALPHA_VAL),
	    mmio_r32(vc, VIDCC_PLL0_USER_CTL), mmio_r32(vc, VIDCC_PLL0_USER_CTL_U), (uint32_t)(hz / 1000u));
	return (mmio_r32(vc, VIDCC_PLL0_MODE) & PLL_LOCK_DET) != 0;
}

/*
 * The core clock's source (video_cc_mvs0_clk_src) from PLL0, divided by one, and updated: F(1600000000,
 * P_VIDEO_CC_PLL0_OUT_MAIN, 1, 0, 0) -- the source in bits 10:8, the divider in 7:0 (clk-rcg2.c) --, switched on
 * for the update as clk_rcg2_shared_enable() does and let go again.
 */
#define RCG_UPDATE               (1u << 0)
#define RCG_ROOT_EN              (1u << 1)
#define RCG_ROOT_OFF             (1u << 31)
#define RCG_SRC_PLL0             (1u << 8)

static bool
iris_rcg_mvs0_on(void)
{
	vm_offset_t vc = g_iris.vidcc;
	uint32_t i, cmd = mmio_r32(vc, VIDCC_MVS0_CMD_RCGR);

	mmio_w32(vc, VIDCC_MVS0_CMD_RCGR, cmd | RCG_ROOT_EN);
	for (i = 0; i < 2000u; i++) {
		if ((mmio_r32(vc, VIDCC_MVS0_CMD_RCGR) & RCG_ROOT_OFF) == 0) {
			break;
		}
		iris_sleep_us(1);
	}
	if (i >= 2000u) {
		iris_say("the core clock's source did not turn on (cmd %#x)\n", mmio_r32(vc, VIDCC_MVS0_CMD_RCGR));
		return false;
	}
	mmio_w32(vc, VIDCC_MVS0_CFG_RCGR, RCG_SRC_PLL0 | 1u);
	mmio_w32(vc, VIDCC_MVS0_CMD_RCGR, mmio_r32(vc, VIDCC_MVS0_CMD_RCGR) | RCG_UPDATE);
	for (i = 0; i < 2000u; i++) {
		if ((mmio_r32(vc, VIDCC_MVS0_CMD_RCGR) & RCG_UPDATE) == 0) {
			break;
		}
		iris_sleep_us(1);
	}
	mmio_w32(vc, VIDCC_MVS0_CMD_RCGR, mmio_r32(vc, VIDCC_MVS0_CMD_RCGR) & ~RCG_ROOT_EN);
	iris_say("the core clock's source: cmd %#x -> %#x, cfg %#x; the dividers the hardware keeps: core %#x, controller %#x\n",
	    cmd, mmio_r32(vc, VIDCC_MVS0_CMD_RCGR), mmio_r32(vc, VIDCC_MVS0_CFG_RCGR), mmio_r32(vc, VIDCC_MVS0_DIV_CDIVR),
	    mmio_r32(vc, VIDCC_MVS0C_DIV2_CDIVR));
	return i < 2000u;
}

/* One of the decoder's node's three resets: a bit of a branch's register, set, waited, cleared (reset-qcom.c). */
static void
iris_reset(vm_offset_t base, uint32_t reg, uint32_t wait_us, const char *what)
{
	uint32_t v = mmio_r32(base, reg);

	mmio_w32(base, reg, v | (1u << ARES_BIT));
	iris_sleep_us(wait_us);
	mmio_w32(base, reg, v & ~(1u << ARES_BIT));
	iris_say("reset %s: %#x of %#x, %u us, then as it was (%#x)\n", what, 1u << ARES_BIT, v, wait_us, mmio_r32(base, reg));
}

static void
iris_show_videocc(const char *when)
{
	vm_offset_t vc = g_iris.vidcc;

	iris_say("videocc %s: domains: controller gdscr %#x cfg %#x; core gdscr %#x cfg %#x\n", when,
	    mmio_r32(vc, VIDCC_MVS0C_GDSCR), mmio_r32(vc, VIDCC_MVS0C_GDSCR + 4), mmio_r32(vc, VIDCC_MVS0_GDSCR),
	    mmio_r32(vc, VIDCC_MVS0_GDSCR + 4));
	iris_say("videocc %s: PLL0: mode %#x opmode %#x l %#x alpha %#x user %#x/%#x config %#x/%#x/%#x test %#x/%#x/%#x/%#x\n", when,
	    mmio_r32(vc, VIDCC_PLL0_MODE), mmio_r32(vc, VIDCC_PLL0_OPMODE), mmio_r32(vc, VIDCC_PLL0_L_VAL),
	    mmio_r32(vc, VIDCC_PLL0_ALPHA_VAL), mmio_r32(vc, VIDCC_PLL0_USER_CTL), mmio_r32(vc, VIDCC_PLL0_USER_CTL_U),
	    mmio_r32(vc, VIDCC_PLL0_CONFIG_CTL), mmio_r32(vc, VIDCC_PLL0_CONFIG_CTL_U), mmio_r32(vc, VIDCC_PLL0_CONFIG_CTL_U1),
	    mmio_r32(vc, VIDCC_PLL0_TEST_CTL), mmio_r32(vc, VIDCC_PLL0_TEST_CTL_U), mmio_r32(vc, VIDCC_PLL0_TEST_CTL_U1),
	    mmio_r32(vc, VIDCC_PLL0_TEST_CTL_U2));
	iris_say("videocc %s: sources: mvs0 cmd %#x cfg %#x; xo cmd %#x cfg %#x; sleep cmd %#x cfg %#x; ahb cmd %#x cfg %#x\n", when,
	    mmio_r32(vc, VIDCC_MVS0_CMD_RCGR), mmio_r32(vc, VIDCC_MVS0_CFG_RCGR), mmio_r32(vc, VIDCC_XO_CMD_RCGR),
	    mmio_r32(vc, VIDCC_XO_CFG_RCGR), mmio_r32(vc, VIDCC_SLEEP_CMD_RCGR), mmio_r32(vc, VIDCC_SLEEP_CMD_RCGR + 4),
	    mmio_r32(vc, VIDCC_AHB_CMD_RCGR), mmio_r32(vc, VIDCC_AHB_CFG_RCGR));
	iris_say("videocc %s: branches: ahb %#x xo %#x sleep %#x core %#x controller %#x shift %#x/%#x; the stock's shift %#x/%#x\n",
	    when, mmio_r32(vc, VIDCC_AHB_CBCR), mmio_r32(vc, VIDCC_XO_CBCR), mmio_r32(vc, VIDCC_SLEEP_CBCR),
	    mmio_r32(vc, VIDCC_MVS0_CBCR), mmio_r32(vc, VIDCC_MVS0C_CBCR), mmio_r32(vc, VIDCC_MVS0_SHIFT_CBCR),
	    mmio_r32(vc, VIDCC_MVS0C_SHIFT_CBCR), mmio_r32(vc, 0x8144u), mmio_r32(vc, 0x8148u));
}

static void
iris_show_gcc(const char *when)
{
	vm_offset_t gcc = g_iris.gcc;

	iris_say("gcc %s: video ahb %#x axi0 %#x axi1 %#x xo %#x\n", when, mmio_r32(gcc, GCC_VIDEO_AHB_CBCR),
	    mmio_r32(gcc, GCC_VIDEO_AXI0_CBCR), mmio_r32(gcc, 0x32024u), mmio_r32(gcc, GCC_VIDEO_XO_CBCR));
}

static void
iris_show_vpu(const char *when)
{
	vm_offset_t mmio = g_iris.mmio;

	iris_say("the decoder %s: ctrl_init %#x ctrl_status %#x arg3 %#x qtbl %#x/%#x uc %#x/%#x sfr %#x; x2rpmh %#x softint %#x/%#x; intr %#x mask %#x\n",
	    when, mmio_r32(mmio, VPU_CTRL_INIT), mmio_r32(mmio, VPU_CTRL_STATUS), mmio_r32(mmio, VPU_CPU_CS_SCIACMDARG3),
	    mmio_r32(mmio, VPU_QTBL_INFO), mmio_r32(mmio, VPU_QTBL_ADDR), mmio_r32(mmio, VPU_UC_REGION_ADDR),
	    mmio_r32(mmio, VPU_UC_REGION_SIZE), mmio_r32(mmio, VPU_SFR_ADDR), mmio_r32(mmio, VPU_CPU_CS_X2RPMH),
	    mmio_r32(mmio, VPU_CPU_CS_H2XSOFTINTEN), mmio_r32(mmio, VPU_CPU_IC_SOFTINT), mmio_r32(mmio, VPU_WRAPPER_INTR_STATUS),
	    mmio_r32(mmio, VPU_WRAPPER_INTR_MASK));
	iris_say("the decoder %s: core clock config %#x power status %#x tz cpu %#x; idle %#x/%#x; bridge %#x\n", when,
	    mmio_r32(mmio, VPU_WRAPPER_CORE_CLOCK_CONFIG), mmio_r32(mmio, VPU_WRAPPER_CORE_POWER_STATUS),
	    mmio_r32(mmio, VPU_WRAPPER_TZ_CPU_STATUS), mmio_r32(mmio, VPU_VCODEC_SS_IDLE_STATUSN),
	    mmio_r32(mmio, VPU_VCODEC_SS_IDLE_STATUSN + 4), mmio_r32(mmio, VPU_CPU_CS_AHB_BRIDGE_SYNC_RESET));
}

static bool iris_recover(void);

/* IRIS_HW_BUS: RPMh's votes, the two gates in the SoC's clock controller, the controller's domain, the bus clocks.
 * `recover': when the controller's domain does not come up (it did not, the second time of runs 366 and 367), the
 * recovery ladder is tried: each step of the way back undone in turn, the domain asked for again after each. */
/*
 * The decoder's clocks, branches and domains said while a session runs -- read only: iris_show_videocc's line and
 * the others', with the VPU's own words --, for the encoder (iris_enc.inc), as its session opens and where
 * the firmware is slow. (Run 567: from some seconds after the decoder was brought up the firmware took thirty times
 * its time for a frame, 2.5 ms becoming 30 to 80 -- the core clock fallen back to the crystal? --; whether PLL0 still
 * is the core's source is what this says.)
 */
void
iris_hw_say_clocks(const char *why)
{
	if (g_iris.vidcc == 0 || g_iris.mmio == 0) {
		return;
	}
	vm_offset_t vc = g_iris.vidcc, mmio = g_iris.mmio;
	static uint8_t *copy;
	static const uint32_t copy_bytes = 2u << 20;
	uint64_t ns = 0, began, read_ns, copy_ns;

	iris_show_videocc(why);
	iris_show_gcc(why);
	iris_show_vpu(why);
	/* (run 569: a slow frame is one the host saw 70 ms late: what a register's read and a megabyte's copying cost just then,
	 * and the low-power states of the VPU's own buses) */
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	began = ns;
	for (unsigned i = 0; i < 256u; i++) {
		(void)mmio_r32(mmio, VPU_WRAPPER_INTR_STATUS);
	}
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	read_ns = ns - began;
	if (copy == NULL && kmem_alloc(kernel_map, (vm_offset_t *)&copy, copy_bytes, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_BSD) != KERN_SUCCESS) {
		copy = NULL;
	}
	copy_ns = 0;
	began = ns;
	if (copy != NULL) {
		memcpy(copy + (copy_bytes >> 1), copy, copy_bytes >> 1);
	}
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	copy_ns = ns - began;
	(void)vc;
	iris_say("the VPU's buses %s: the debug bridge's lpi %#x/%#x, the cpu noc lpi %#x/%#x, the mvp noc lpi %#x/%#x (its clock control %#x, spare %#x), x2rpmh %#x, the bridge sync reset %#x; a register read %llu ns, %u KB copied in %llu us\n",
	    why, mmio_r32(mmio, VPU_WRAPPER_DEBUG_BRIDGE_LPI_CONTROL), mmio_r32(mmio, VPU_WRAPPER_DEBUG_BRIDGE_LPI_STATUS),
	    mmio_r32(mmio, VPU_WRAPPER_IRIS_CPU_NOC_LPI_CONTROL), mmio_r32(mmio, VPU_WRAPPER_IRIS_CPU_NOC_LPI_STATUS),
	    mmio_r32(mmio, VPU_AON_MVP_NOC_LPI_CONTROL), mmio_r32(mmio, VPU_AON_MVP_NOC_LPI_STATUS),
	    mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_CLK_CONTROL), mmio_r32(mmio, VPU_AON_SPARE), mmio_r32(mmio, VPU_CPU_CS_X2RPMH),
	    mmio_r32(mmio, VPU_CPU_CS_AHB_BRIDGE_SYNC_RESET), (unsigned long long)(read_ns / 256u), copy_bytes >> 11,
	    (unsigned long long)(copy_ns / 1000u));
}

static bool
iris_bus_on(bool recover)
{
	static const uint32_t gates[2] = { GCC_VIDEO_AHB_CBCR, GCC_VIDEO_XO_CBCR };
	static const char *const gate_names[2] = { "gcc video ahb", "gcc video xo" };
	vm_offset_t vc = g_iris.vidcc;

	if (!iris_rails(IRIS_RAIL_LEVEL, false)) {
		return false;
	}
	iris_show_gcc("as found");
	g_iris.gcc_axi0_as_found = (mmio_r32(g_iris.gcc, GCC_VIDEO_AXI0_CBCR) & CBCR_ENABLE) != 0;
	/* (the tablet's mainline port: "videocc registers sit behind these two gates (GCC_VIDEO_AHB_CLK/XO_CLK)") */
	for (uint32_t g = 0; g < 2; g++) {
		g_iris.gcc_gates_as_found[g] = (mmio_r32(g_iris.gcc, gates[g]) & CBCR_ENABLE) != 0;
		if (!iris_branch_on(g_iris.gcc, gates[g], false, gate_names[g])) {
			return false;
		}
	}
	uint32_t gdscr = mmio_r32(vc, VIDCC_MVS0C_GDSCR), cfg = mmio_r32(vc, VIDCC_MVS0C_GDSCR + 4);
	iris_say("videocc as found, the controller's domain's: gdscr %#x cfg %#x; the core's: gdscr %#x cfg %#x\n", gdscr, cfg,
	    mmio_r32(vc, VIDCC_MVS0_GDSCR), mmio_r32(vc, VIDCC_MVS0_GDSCR + 4));
	/* the controller's domain first: the clock controller's registers answer once it is up */
	if (!iris_gdsc_on(vc, VIDCC_MVS0C_GDSCR, "mvs0c")) {
		if (!recover || !iris_recover()) {
			return false;
		}
	}
	iris_show_videocc("as found");
	/* the three branches the clock controller's driver switches on at its probe (video_cc_sm8650_critical_cbcrs) */
	if (!iris_branch_on(vc, VIDCC_AHB_CBCR, true, "videocc ahb") ||
	    !iris_branch_on(vc, VIDCC_XO_CBCR, true, "videocc xo") ||
	    !iris_branch_on(vc, VIDCC_SLEEP_CBCR, true, "videocc sleep")) {
		return false;
	}
	iris_show_videocc("with the bus clocks on");
	g_iris.reached = IRIS_HW_BUS;
	return true;
}

/* IRIS_HW_CLOCKS: ... and PLL0, the core clock's source, the three resets, the decoder's clocks and the core's domain
 * (iris_vpu_power_on_controller(), iris_vpu_power_on_hw()), the preset register and the interrupt mask. */
static bool
iris_clocks_on(void)
{
	vm_offset_t vc = g_iris.vidcc, gcc = g_iris.gcc, mmio = g_iris.mmio;

	if (!iris_pll0_on() || !iris_rcg_mvs0_on()) {
		return false;
	}
	/* the node's resets, each asserted and released (sm8650_clk_reset_table: "bus", "xo", "core") */
	iris_reset(gcc, GCC_VIDEO_AXI0_ARES, 1, "bus (gcc video axi0)");
	iris_reset(vc, VIDCC_XO_ARES, 100, "xo");
	iris_reset(vc, VIDCC_MVS0C_ARES, 1000, "core (the controller's clock)");
	/* "iface" (GCC_VIDEO_AXI0_CLK, nothing to wait for: BRANCH_HALT_SKIP) and "core" (video_cc_mvs0c_clk) */
	if (!iris_branch_on(gcc, GCC_VIDEO_AXI0_CBCR, false, "gcc video axi0 (\"iface\")") ||
	    !iris_branch_on(vc, VIDCC_MVS0C_CBCR, true, "videocc mvs0c (\"core\")")) {
		return false;
	}
	/* the core's domain, and "vcodec0_core" (video_cc_mvs0_clk) */
	if (!iris_gdsc_on(vc, VIDCC_MVS0_GDSCR, "mvs0") ||
	    !iris_branch_on(vc, VIDCC_MVS0_CBCR, false, "videocc mvs0 (\"vcodec0_core\")")) {
		return false;
	}
	iris_show_videocc("with the clocks on");
	/* what iris_vpu_power_on() ends with, before the firmware is loaded: the VPU 3.x's one preset (CORE_CLK_RUN), and the
	 * Xtensa's interrupt to the host unmasked -- the two accesses of the decoder's registers Linux makes before TrustZone has
	 * the firmware; nothing else of them is read until then */
	mmio_w32(mmio, VPU_WRAPPER_CORE_CLOCK_CONFIG, 0);
	mmio_w32(mmio, VPU_WRAPPER_INTR_MASK, mmio_r32(mmio, VPU_WRAPPER_INTR_MASK) & ~(0xcu));
	g_iris.reached = IRIS_HW_CLOCKS;
	return true;
}

/* ---- PAS 9: the firmware into its memory, authenticated, started ------------------------------------------------ */

#define PAS_INIT_IMAGE            0x42000201ULL
#define PAS_MEM_SETUP             0x42000202ULL
#define PAS_AUTH_AND_RESET        0x42000205ULL
#define PAS_SHUTDOWN              0x42000206ULL
#define PAS_MEM_PROTECT_VIDEO_VAR 0x42000c08ULL
#define SCM_FOUR_VALUES           4                       /* four: four numbers */

static bool
iris_pas_call(uint64_t cmd, uint64_t arginfo, uint64_t a1, uint64_t a2)
{
	uint64_t ans = ~0ULL;
	int32_t st = hakios_scm_call(cmd, arginfo, IRIS_PAS_ID, a1, a2, &ans);

	if (st != 0 || ans != 0) {
		iris_say("PAS 9 call %#llx: TrustZone returns %d, its answer %#llx\n", (unsigned long long)cmd, st,
		    (unsigned long long)ans);
		return false;
	}
	return true;
}

static bool
iris_pas_authenticate(void)
{
	struct iris_mbn_image img;
	uint64_t meta_pa = 0, ans = ~0ULL, wrong = 0;
	vm_offset_t meta_va = 0;
	int32_t st;

	if (g_iris.pas_authed) {
		return true;
	}
	if (!iris_hw_probe_firmware() || !iris_mbn_parse(g_iris.fw_data, g_iris.fw_size, &img)) {
		return false;
	}

	/* TrustZone reads the header and the hash table through one physical address: one page of ours holds both */
	if (g_iris.pas_meta == 0 && kmem_alloc(kernel_map, &g_iris.pas_meta, PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_BSD) != KERN_SUCCESS) {
		return false;
	}
	if (PAGE_SIZE >= IRIS_MBN_META_MAX) {
		meta_va = g_iris.pas_meta;
		meta_pa = kvtophys(meta_va);
	}
	if (meta_va == 0 || meta_pa == 0 || (meta_pa & 0xfffULL) != 0) {
		iris_say("no page of ours for the image's header (%u bytes)\n", img.header_size + img.hash_size);
		return false;
	}

	memset((void *)meta_va, 0, IRIS_MBN_META_MAX);
	memcpy((void *)meta_va, g_iris.fw_data, img.header_size);
	memcpy((void *)(meta_va + img.header_size), g_iris.fw_data + img.hash_off, img.hash_size);
	iris_cache_clean_inval((const void *)meta_va, IRIS_MBN_META_MAX);

	iris_say("about to hand TrustZone the image's header (%u bytes) and its hash (%u bytes), to check its signature\n",
	    img.header_size, img.hash_size);
	st = hakios_scm_call(PAS_INIT_IMAGE, SCM_VALUE_AND_BUFFER, IRIS_PAS_ID, meta_pa, 0, &ans);
	if (st != 0 || ans != 0) {
		iris_say("PAS 9 INIT_IMAGE: TrustZone returns %d, its answer %#llx: asked again as the reference port's phone takes it\n",
		    st, (unsigned long long)ans);
		st = hakios_scm_call(PAS_INIT_IMAGE, 0x22ULL, IRIS_PAS_ID, meta_pa, 0, &ans);
	}
	if (st != 0 || ans != 0) {
		iris_say("PAS 9 INIT_IMAGE FAILED: TrustZone returns %d, its answer %#llx (the image is not one this tablet signed?)\n",
		    st, (unsigned long long)ans);
		return false;
	}
	iris_say("TrustZone took the image's signature\n");
	if (!iris_pas_call(PAS_MEM_SETUP, SCM_THREE_VALUES, IRIS_VIDEO_MEM_PHYS, img.total_mem_size)) {
		return false;
	}
	iris_say("TrustZone is told where the image will be: %#llx, %#x bytes\n", (unsigned long long)IRIS_VIDEO_MEM_PHYS,
	    img.total_mem_size);

	/* the whole region cleared, the segments written through a write-combining window and read back (qcom_mdt_load()) */
	volatile uint8_t *carveout = (volatile uint8_t *)ml_io_map_unmappable((vm_offset_t)IRIS_VIDEO_MEM_PHYS,
	    IRIS_VIDEO_MEM_SIZE, VM_WIMG_WCOMB);
	if (carveout == NULL) {
		iris_say("the firmware's memory (%#llx, %#x bytes) is not mapped\n", (unsigned long long)IRIS_VIDEO_MEM_PHYS,
		    IRIS_VIDEO_MEM_SIZE);
		return false;
	}
	for (uint64_t at = 0; at < IRIS_VIDEO_MEM_SIZE; at += 8u) {
		*(volatile uint64_t *)(carveout + at) = 0ULL;
	}
	for (uint32_t i = 0; i < img.seg_count; i++) {
		const struct iris_mbn_seg *s = &img.segs[i];
		uint32_t at = (uint32_t)(s->paddr - img.min_paddr);
		const uint8_t *src = g_iris.fw_data + s->file_off;
		uint64_t w;

		for (uint32_t j = 0; j + 8u <= s->file_sz; j += 8u) {
			memcpy(&w, src + j, sizeof(w));
			*(volatile uint64_t *)(carveout + at + j) = w;
			if (*(volatile uint64_t *)(carveout + at + j) != w) {
				wrong++;
			}
		}
		if ((s->file_sz & 7u) != 0) {
			uint32_t j = s->file_sz & ~7u;
			w = 0;
			memcpy(&w, src + j, s->file_sz - j);
			*(volatile uint64_t *)(carveout + at + j) = w;
		}
	}
	__asm__ volatile("dsb sy" ::: "memory");
	ml_io_unmap((vm_offset_t)carveout, IRIS_VIDEO_MEM_SIZE);
	if (wrong != 0) {
		iris_say("the firmware's memory does not hold what was written (%llu words differ): nothing is started\n",
		    (unsigned long long)wrong);
		return false;
	}
	iris_say("%u segments written into the firmware's memory and read back\n", img.seg_count);

	/* AUTH_AND_RESET can start firmware before an error or interrupted reply. */
	g_iris.pas_shutdown_required = true;
	g_iris.dma_shutdown_unconfirmed = true;
	__asm__ volatile("dsb sy" ::: "memory");
	iris_say("about to ask TrustZone to authenticate the image and take the decoder out of reset\n");
	if (!iris_pas_call(PAS_AUTH_AND_RESET, SCM_ONE_VALUE, 0, 0)) {
		return false;
	}
	iris_say("TrustZone authenticated the image and took the decoder out of reset (%u segments, %#x bytes)\n", img.seg_count,
	    img.total_mem_size);
	iris_show_vpu("out of reset, before CTRL_INIT");

	/* the protected video memory's ranges (tz_cp_config_vpu3): Linux stops here if TrustZone will not take them */
	st = hakios_scm_call_four(PAS_MEM_PROTECT_VIDEO_VAR, SCM_FOUR_VALUES, 0, 0x25800000ULL, 0x01000000ULL, 0x24800000ULL,
	    &ans);
	iris_say("the protected video memory's ranges told to TrustZone: TrustZone returns %d, its answer %#llx\n", st,
	    (unsigned long long)ans);
	g_iris.pas_authed = true;
	return true;
}

/*
 * The queues' memory not cached for the processor. The reference port kept it cached and maintained the cache by hand;
 * but a queue header's word of the firmware's and one of ours share a 64-byte line (the command queue's read index
 * and write index; the message queue's write index and read index), and a clean of the line writes the firmware's
 * word back as it was older: the firmware took commands twice (run 375: the raw port's subscriptions and START
 * answered twice, the second START with HFI_ERROR_INVALID_STATE; run 374: a picture buffer handed back twice). Linux
 * keeps these queues not cached and maintains nothing; so the pages are made Normal non-cacheable here, as they are
 * allocated and still without a line in any cache, and nothing of them is cached on either side.
 */
static bool
iris_queues_not_cached(void)
{
	if (g_iris.queues_not_cached) {
		return true;
	}
	uint32_t pages = 0;
	for (vm_offset_t at = 0; at < g_iris.uc_region.size; at += PAGE_SIZE) {
		uint64_t pa = kvtophys(g_iris.uc_region.kva + at);
		if (pa == 0 || (pa & (uint64_t)PAGE_MASK) != 0) {
			iris_say("the queues' memory: page %u is not where it was taken for\n", pages);
			return false;
		}
		ppnum_t pn = (ppnum_t)(pa >> PAGE_SHIFT);
		pmap_set_cache_attributes(pn, VM_WIMG_WCOMB);
		if ((pmap_cache_attributes(pn) & VM_WIMG_MASK) != VM_WIMG_WCOMB) {
			iris_say("the queues' memory: page %u keeps its memory type %#x: the cache is maintained by hand, as before\n",
			    pages, pmap_cache_attributes(pn));
			return false;
		}
		pages++;
	}
	g_iris.queues_not_cached = true;
	iris_say("the queues' %u bytes are not cached for the processor: %u pages of %#x\n", g_iris.uc_region.size, pages,
	    PAGE_SIZE);
	return true;
}

/* ---- the firmware started, HFI's system initialization -------------------------------------------------------- */

static bool
iris_boot_controller(void)
{
	/*
	 * The queues' table and the firmware's last words, as iris_hfi_queues_init() lays them out: the table (0x1c8 bytes
	 * with its three queue headers) with the three queues behind it, 0xc8000 bytes each, and 4 KiB for the last words.
	 */
	if (g_iris.uc_region.kva == 0 &&
	    !iris_dma_alloc_map(&g_iris.uc_region, IRIS_IOVA_UC, IRIS_IOVA_UC_SIZE, false)) {
		return false;
	}
	if (g_iris.sfr_region.kva == 0 &&
	    !iris_dma_alloc_map(&g_iris.sfr_region, IRIS_IOVA_SFR, IRIS_IOVA_SFR_SIZE, false)) {
		return false;
	}
	if (!iris_queues_not_cached()) {
		return false;
	}

	memset((void *)g_iris.uc_region.kva, 0, g_iris.uc_region.size);
	memset((void *)g_iris.sfr_region.kva, 0, g_iris.sfr_region.size);

	struct hfi_queue_table_header *tbl = (struct hfi_queue_table_header *)g_iris.uc_region.kva;
	tbl->version = 0;
	tbl->size = 0x1c8u;
	tbl->qhdr0_offset = 0x120u;
	tbl->qhdr_size = sizeof(struct hfi_queue_header);
	tbl->num_q = 3u;
	tbl->num_active_q = 3u;

	struct hfi_queue_header *qhdr = (struct hfi_queue_header *)(g_iris.uc_region.kva + 0x120u);
	const uint32_t q_starts[3] = {
		IRIS_IOVA_UC + IRIS_HFI_CMDQ_OFF,
		IRIS_IOVA_UC + IRIS_HFI_MSGQ_OFF,
		IRIS_IOVA_UC + IRIS_HFI_DBGQ_OFF,
	};
	for (uint32_t i = 0; i < 3u; i++) {
		qhdr[i].status = 1u;
		qhdr[i].start_addr = q_starts[i];
		qhdr[i].type = 0x01010000u | i;
		qhdr[i].q_size = IRIS_HFI_Q_DWORDS;
		qhdr[i].pkt_size = 0;
		qhdr[i].rx_wm = 1u;
		qhdr[i].tx_wm = 1u;
		/* (iris_hfi_queue_set_header(): no interrupt is wanted for the debug queue's messages) */
		qhdr[i].rx_req = i < 2u ? 1u : 0u;
		qhdr[i].tx_req = 0u;
	}
	*(uint32_t *)g_iris.sfr_region.kva = IRIS_IOVA_SFR_SIZE;
	iris_cache_clean_inval((const void *)g_iris.uc_region.kva, g_iris.uc_region.size);
	iris_cache_clean_inval((const void *)g_iris.sfr_region.kva, g_iris.sfr_region.size);

	/* iris_vpu_boot_firmware(): where the queues are, the last words' address (and 1: HFI Gen2), the firmware started */
	vm_offset_t mmio = g_iris.mmio;

	mmio_w32(mmio, VPU_UC_REGION_ADDR, IRIS_IOVA_UC);
	mmio_w32(mmio, VPU_UC_REGION_SIZE, IRIS_IOVA_UC_SIZE);
	mmio_w32(mmio, VPU_QTBL_ADDR, IRIS_IOVA_UC);
	mmio_w32(mmio, VPU_QTBL_INFO, 1u);
	mmio_w32(mmio, VPU_SFR_ADDR, IRIS_IOVA_SFR | 1u);
	mmio_w32(mmio, VPU_CTRL_INIT, 1u);
	mmio_w32(mmio, VPU_CPU_CS_SCIACMDARG3, 1u);
	uint32_t i, status = 0;
	for (i = 0; i < 2000u; i++) {
		status = mmio_r32(mmio, VPU_CTRL_STATUS);
		if ((status & VPU_CTRL_ERROR_STATUS_M) == 0x4u) {
			iris_say("the firmware says the queue region's setting is invalid (ctrl_status %#x)\n", status);
			return false;
		}
		if ((status & 1u) != 0) {
			break;
		}
		iris_sleep_us(100);
	}
	iris_show_vpu("after CTRL_INIT");
	if ((status & 1u) == 0) {
		iris_say("the firmware did not come up in %u ms (ctrl_status %#x)\n", i / 10u, status);
		return false;
	}
	mmio_w32(mmio, VPU_CPU_CS_H2XSOFTINTEN, 1u);
	mmio_w32(mmio, VPU_CPU_CS_X2RPMH, 0u);
	return iris_hfi_sys_init();
}

/* ---- on the way back to the loader, and the cycle that tries the same while the system runs ------------------------ */

/*
 * Boot-args of the bring-up, read once (iris_hw_ensure_ready):
 *   iris_quiesce=N   what is put away on a run's way out, while the system still runs (osfmk/arm64/loader_return.c:
 *                    the decoder first of all, by hakios_iris_stop), as far as N says: 0 nothing but the firmware's shutdown
 *                    (through TrustZone) and the SMMU's context; 1 what was seen to come back in run 364 (the controller's
 *                    domain, the gates, the votes) where the clocks were never switched on, nothing where they were; 2 (the
 *                    default) all of it but the two rails (iris_rails_back): the firmware, the SMMU's context, the clocks,
 *                    the domains and the resets -- with which the way out came home in runs 393 and 394 (365 hung with it made later)
 *   iris_cycle=1     once brought up, the decoder is put away as on the way back (each step said), and brought up again:
 *                    the same register writes, tried while the system still runs and its log still reaches the host.
 *   iris_slow=1      two seconds before each step of putting it away, that each step's line is carried away before the next.
 *   iris_rails_back=1 the two rails (mmcx.lvl, mxc.lvl) are given back at the end of the put-away. Not by default: nothing else
 *                    of this kernel votes the first, the display controller runs on it, no run that gave them back came to the
 *                    loader (runs 384, 386, 387, 388), and with them left voted the way out comes back with the decoder put
 *                    away in full (runs 393, 394); they stay as the stock holds them from its own boot
 */
#define IRIS_QUIESCE_NOTHING     0
#define IRIS_QUIESCE_BUS         1
#define IRIS_QUIESCE_ALL         2

static int32_t iris_quiesce_mode = IRIS_QUIESCE_ALL;
static int32_t iris_cycle, iris_slow;
/*
 * Boot-arg iris_rails_back=1: the two rails are given back at the end of the put-away, as was done up to run 388.
 * Nothing else of this kernel votes mmcx.lvl, and the display controller runs on it (Linux's sm8650.dtsi: dispcc and
 * dsi0 have RPMHPD_MMCX); the GPU has a vote of its own on mxc.lvl; the stock software holds both from its own boot on.
 * No run that gave them back came to the loader (384, 386, 387: reset by the watchdog nine seconds after the banner; 388:
 * the same after a pause of its own -- patch-iris-u880-17.py's head and patch-iris-u880-20.py's), and with them left voted
 * the way out came back with the decoder put away in full (393, 394). So they are left as they were found.
 */
static int32_t iris_rails_back;

/* Between two steps of putting the decoder away: with iris_slow=1, a pause that lets a line be read from the log. */
static void
iris_step(const char *what)
{
	if (iris_slow) {
		iris_say("next, in two seconds: %s\n", what);
		iris_sleep_us(2000000);
	}
}

static void
iris_reset_quiet(vm_offset_t base, uint32_t reg, uint32_t wait_us)
{
	uint32_t v = mmio_r32(base, reg);

	mmio_w32(base, reg, v | (1u << ARES_BIT));
	iris_sleep_us(wait_us);
	mmio_w32(base, reg, v & ~(1u << ARES_BIT));
}

/* Poll a register's bits: true when `mask` has the wanted value (zero or all of mask) within `tries` sleeps. */
static bool
iris_poll(vm_offset_t base, uint32_t reg, uint32_t mask, uint32_t wanted, uint32_t tries, uint32_t us)
{
	for (uint32_t i = 0; i < tries; i++) {
		if ((mmio_r32(base, reg) & mask) == wanted) {
			return true;
		}
		iris_sleep_us(us);
	}
	return false;
}

/*
 * iris_vpu33_power_off_hardware(), then iris_vpu_power_off_hw(): the core's side. Where Linux goes on to the next step
 * without what it waited for, so does this.
 */
static void
iris_off_core(bool *stopped)
{
	vm_offset_t mmio = g_iris.mmio, vc = g_iris.vidcc;

	iris_step("the core's side: the firmware's clock let run, its pipes waited for idle");
	/* MSK_SIGNAL_FROM_TENSILICA | MSK_CORE_POWER_ON */
	mmio_w32(mmio, VPU_CPU_CS_X2RPMH, 0x3u);
	if ((mmio_r32(mmio, VPU_WRAPPER_CORE_POWER_STATUS) & 0x2u) == 0) {
		iris_say("off: the core's power is collapsed already: its clock and its domain are put away\n");
		goto off;
	}
	iris_say("off: the core's power is on (status %#x)\n", mmio_r32(mmio, VPU_WRAPPER_CORE_POWER_STATUS));
	if (mmio_r32(mmio, VPU_WRAPPER_CORE_CLOCK_CONFIG) != 0) {
		mmio_w32(mmio, VPU_WRAPPER_CORE_CLOCK_CONFIG, 0);
	}
	bool idle = true;
	for (uint32_t pipe = 0; pipe < IRIS_VPP_PIPES && idle; pipe++) {
		idle = iris_poll(mmio, VPU_VCODEC_SS_IDLE_STATUSN + 4u * pipe, 0x400000u, 0x400000u, 10u, 2000u);
	}
	iris_say("off: the pipes are %s (idle %#x/%#x)\n", idle ? "idle" : "NOT idle: gone on from there, as Linux does",
	    mmio_r32(mmio, VPU_VCODEC_SS_IDLE_STATUSN), mmio_r32(mmio, VPU_VCODEC_SS_IDLE_STATUSN + 4));
	if (idle) {
		/* the NoC's low-power handshake: asked for until it is done, or denied and not active */
		iris_step("the core's side: the NoC's low-power handshake");
		uint32_t reg = 0;
		bool done = false;
		for (uint32_t count = 0; count < 1000u; count++) {
			mmio_w32(mmio, VPU_AON_MVP_NOC_LPI_CONTROL, 1u);
			iris_sleep_us(15);
			reg = mmio_r32(mmio, VPU_AON_MVP_NOC_LPI_STATUS);
			done = (reg & 0x1u) != 0;
			if (done || (reg & 0x6u) == 0) {
				break;
			}
			mmio_w32(mmio, VPU_AON_MVP_NOC_LPI_CONTROL, 0);
			iris_sleep_us(15);
		}
		if (!iris_poll(mmio, VPU_AON_MVP_NOC_LPI_STATUS, 0x1u, 0x1u, 2000u, 200u)) {
			iris_say("off: the NoC did not finish its low-power handshake (status %#x): gone on from there\n",
			    mmio_r32(mmio, VPU_AON_MVP_NOC_LPI_STATUS));
			done = false;
		}
		mmio_w32(mmio, VPU_AON_MVP_NOC_LPI_CONTROL, 0);
		iris_say("off: the NoC's low-power handshake %s (status %#x)\n", done ? "is done" : "is not done",
		    mmio_r32(mmio, VPU_AON_MVP_NOC_LPI_STATUS));
		iris_step("the core's side: the AHB bridge's reset");
		mmio_w32(mmio, VPU_CPU_CS_AHB_BRIDGE_SYNC_RESET, 0x3u);
		mmio_w32(mmio, VPU_CPU_CS_AHB_BRIDGE_SYNC_RESET, 0x2u);
		mmio_w32(mmio, VPU_CPU_CS_AHB_BRIDGE_SYNC_RESET, 0);
	}
off:
	iris_step("the core's clock and its domain");
	/* iris_vpu_power_off_hw(): "vcodec0_core", the core's domain */
	iris_branch_off(vc, VIDCC_MVS0_CBCR, "off: videocc mvs0 (\"vcodec0_core\")");
	if (!iris_gdsc_off(vc, VIDCC_MVS0_GDSCR, "mvs0")) {
		*stopped = false;
	}
}

/* iris_vpu33_power_off_controller(): the controller's side, then its clock and its domain (disable_power). */
static void
iris_off_controller(void)
{
	vm_offset_t mmio = g_iris.mmio, vc = g_iris.vidcc, gcc = g_iris.gcc;

	iris_step("the controller's side: the firmware's clock and the NoC's low-power handshakes");
	mmio_w32(mmio, VPU_CPU_CS_X2RPMH, 0x3u);
	uint32_t t;
	for (t = 0; t < 2000u && (mmio_r32(mmio, VPU_WRAPPER_IRIS_CPU_NOC_LPI_STATUS) & 0x1u) == 0; t++) {
		mmio_w32(mmio, VPU_WRAPPER_IRIS_CPU_NOC_LPI_CONTROL, 1u);
		iris_sleep_us(200);
	}
	iris_say("off: the CPU NoC's low-power handshake %s (status %#x)\n", t < 2000u ? "is done" : "did not finish",
	    mmio_r32(mmio, VPU_WRAPPER_IRIS_CPU_NOC_LPI_STATUS));
	for (t = 0; t < 2000u && mmio_r32(mmio, VPU_WRAPPER_DEBUG_BRIDGE_LPI_STATUS) != 0; t++) {
		mmio_w32(mmio, VPU_WRAPPER_DEBUG_BRIDGE_LPI_CONTROL, 0);
		iris_sleep_us(200);
	}
	iris_say("off: the debug bridge's low-power handshake %s (status %#x)\n", t < 2000u ? "is done" : "did not finish",
	    mmio_r32(mmio, VPU_WRAPPER_DEBUG_BRIDGE_LPI_STATUS));
	iris_step("the controller's side: the AXI clock and the clock halted, the FIFO reset, the three resets");
	mmio_w32(mmio, VPU_WRAPPER_TZ_CTL_AXI_CLOCK_CONFIG, 0x3u);
	mmio_w32(mmio, VPU_WRAPPER_TZ_QNS4PDXFIFO_RESET, 1u);
	mmio_w32(mmio, VPU_WRAPPER_TZ_QNS4PDXFIFO_RESET, 0);
	mmio_w32(mmio, VPU_WRAPPER_TZ_CTL_AXI_CLOCK_CONFIG, 0);
	iris_reset_quiet(gcc, GCC_VIDEO_AXI0_ARES, 1);
	iris_reset_quiet(vc, VIDCC_XO_ARES, 100);
	iris_reset_quiet(vc, VIDCC_MVS0C_ARES, 1000);
	iris_say("off: the three resets made (axi0 %#x, xo %#x, core %#x)\n", mmio_r32(gcc, GCC_VIDEO_AXI0_ARES),
	    mmio_r32(vc, VIDCC_XO_ARES), mmio_r32(vc, VIDCC_MVS0C_ARES));
	iris_step("the controller's side: the NoC's clock halted and reset, the bus's reset");
	mmio_w32(mmio, VPU_AON_MVP_NOC_CORE_CLK_CONTROL, mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_CLK_CONTROL) | 0x1u);
	mmio_w32(mmio, VPU_AON_MVP_NOC_CORE_SW_RESET, mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_SW_RESET) | 0x1u);
	iris_say("off: the NoC's clock halted and reset; the spare register %s (%#x)\n",
	    iris_poll(mmio, VPU_AON_SPARE, 0x1u, 0, 50u, 1000u) ? "is clear" : "did not clear", mmio_r32(mmio, VPU_AON_SPARE));
	mmio_w32(mmio, VPU_AON_SPARE, mmio_r32(mmio, VPU_AON_SPARE) | 0x2u);
	mmio_w32(gcc, GCC_VIDEO_AXI0_ARES, mmio_r32(gcc, GCC_VIDEO_AXI0_ARES) | (1u << ARES_BIT));
	mmio_w32(mmio, VPU_AON_MVP_NOC_CORE_SW_RESET, mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_SW_RESET) & ~0x1u);
	iris_sleep_us(90);
	mmio_w32(gcc, GCC_VIDEO_AXI0_ARES, mmio_r32(gcc, GCC_VIDEO_AXI0_ARES) & ~(1u << ARES_BIT));
	mmio_w32(mmio, VPU_AON_SPARE, 0);
	mmio_w32(mmio, VPU_AON_MVP_NOC_CORE_CLK_CONTROL, mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_CLK_CONTROL) & ~0x1u);
	iris_say("off: the NoC's clock runs again, its reset is over (control %#x, reset %#x, spare %#x)\n",
	    mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_CLK_CONTROL), mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_SW_RESET),
	    mmio_r32(mmio, VPU_AON_SPARE));
}

/* clk_rcg2_shared_disable(): the core clock's source parked at the crystal (the safe source), switched on for the update as
 * at its setting, and let go: what the clock tree looks like to Linux after the decoder's clocks are disabled. */
static void
iris_source_park(void)
{
	vm_offset_t vc = g_iris.vidcc;
	uint32_t cmd = mmio_r32(vc, VIDCC_MVS0_CMD_RCGR);

	mmio_w32(vc, VIDCC_MVS0_CMD_RCGR, cmd | RCG_ROOT_EN);
	bool on = iris_poll(vc, VIDCC_MVS0_CMD_RCGR, RCG_ROOT_OFF, 0, 2000u, 1u);
	mmio_w32(vc, VIDCC_MVS0_CFG_RCGR, 0);
	mmio_w32(vc, VIDCC_MVS0_CMD_RCGR, mmio_r32(vc, VIDCC_MVS0_CMD_RCGR) | RCG_UPDATE);
	bool updated = iris_poll(vc, VIDCC_MVS0_CMD_RCGR, RCG_UPDATE, 0, 2000u, 1u);
	mmio_w32(vc, VIDCC_MVS0_CMD_RCGR, mmio_r32(vc, VIDCC_MVS0_CMD_RCGR) & ~RCG_ROOT_EN);
	iris_say("off: the core clock's source parked at the crystal (cmd %#x -> %#x, cfg %#x%s%s)\n", cmd,
	    mmio_r32(vc, VIDCC_MVS0_CMD_RCGR), mmio_r32(vc, VIDCC_MVS0_CFG_RCGR), on ? "" : "; THE SOURCE DID NOT TURN ON",
	    updated ? "" : "; THE UPDATE DID NOT END");
}

/* The controller's domain asked for again: collapsed and let up once more, its answer waited for. */
static bool
iris_domain_again(uint32_t gdscr, const char *name)
{
	uint32_t v = mmio_r32(g_iris.vidcc, gdscr);

	mmio_w32(g_iris.vidcc, gdscr, v | GDSC_SW_COLLAPSE);
	iris_sleep_us(200);
	return iris_gdsc_on(g_iris.vidcc, gdscr, name);
}

/*
 * The recovery ladder (iris_cycle=2): the controller's domain did not come up after the way back's writes. Each of them
 * is undone in turn, from what the clock tree would look like under Linux to the way back's own, and after each the
 * domain is asked for again: the step after which it comes up is the one whose absence kept it down.
 */
static bool
iris_recover(void)
{
	static const char *const steps[] = {
		"1: the core clock's source at the crystal (as Linux parks it), and PLL0 running",
		"2: the NoC's low-power requests taken back",
		"3: the AON NoC's clock and reset again",
		"4: the three resets again",
		"5: the SoC's clock controller's two gates off and on again",
		"6: the core's domain up, then off again",
		"7: a second's wait",
	};
	vm_offset_t vc = g_iris.vidcc, mmio = g_iris.mmio, gcc = g_iris.gcc;

	iris_say("the recovery ladder (iris_cycle=%d): the controller's domain is asked for again after each step\n", iris_cycle);
	for (uint32_t n = 0; n < sizeof(steps) / sizeof(steps[0]); n++) {
		iris_step(steps[n]);
		switch (n) {
		case 0:
			iris_source_park();
			iris_say("recovery 1: PLL0 %s (mode %#x)\n", iris_pll_run() ? "runs" : "does not run", mmio_r32(vc, VIDCC_PLL0_MODE));
			break;
		case 1:
			mmio_w32(mmio, VPU_WRAPPER_IRIS_CPU_NOC_LPI_CONTROL, 0);
			mmio_w32(mmio, VPU_WRAPPER_DEBUG_BRIDGE_LPI_CONTROL, 0);
			mmio_w32(mmio, VPU_AON_MVP_NOC_LPI_CONTROL, 0);
			break;
		case 2:
			mmio_w32(mmio, VPU_AON_MVP_NOC_CORE_CLK_CONTROL, mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_CLK_CONTROL) | 0x1u);
			mmio_w32(mmio, VPU_AON_MVP_NOC_CORE_SW_RESET, mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_SW_RESET) | 0x1u);
			iris_sleep_us(1000);
			mmio_w32(mmio, VPU_AON_MVP_NOC_CORE_SW_RESET, mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_SW_RESET) & ~0x1u);
			iris_sleep_us(90);
			mmio_w32(mmio, VPU_AON_SPARE, 0);
			mmio_w32(mmio, VPU_AON_MVP_NOC_CORE_CLK_CONTROL, mmio_r32(mmio, VPU_AON_MVP_NOC_CORE_CLK_CONTROL) & ~0x1u);
			break;
		case 3:
			iris_reset_quiet(gcc, GCC_VIDEO_AXI0_ARES, 1);
			iris_reset_quiet(vc, VIDCC_XO_ARES, 100);
			iris_reset_quiet(vc, VIDCC_MVS0C_ARES, 1000);
			break;
		case 4:
			mmio_w32(gcc, GCC_VIDEO_AHB_CBCR, mmio_r32(gcc, GCC_VIDEO_AHB_CBCR) & ~CBCR_ENABLE);
			mmio_w32(gcc, GCC_VIDEO_XO_CBCR, mmio_r32(gcc, GCC_VIDEO_XO_CBCR) & ~CBCR_ENABLE);
			iris_sleep_us(2000);
			mmio_w32(gcc, GCC_VIDEO_AHB_CBCR, mmio_r32(gcc, GCC_VIDEO_AHB_CBCR) | CBCR_ENABLE);
			mmio_w32(gcc, GCC_VIDEO_XO_CBCR, mmio_r32(gcc, GCC_VIDEO_XO_CBCR) | CBCR_ENABLE);
			break;
		case 5:
			if (iris_gdsc_on(vc, VIDCC_MVS0_GDSCR, "mvs0")) {
				iris_gdsc_off(vc, VIDCC_MVS0_GDSCR, "mvs0");
			}
			break;
		default:
			iris_sleep_us(1000000);
			break;
		}
		if (iris_domain_again(VIDCC_MVS0C_GDSCR, "mvs0c")) {
			iris_say("recovery: the controller's domain is up after step %u (%s)\n", n + 1u, steps[n]);
			return true;
		}
	}
	iris_say("recovery: NOTHING brings the controller's domain up again in this boot (gdscr %#x cfg %#x)\n",
	    mmio_r32(vc, VIDCC_MVS0C_GDSCR), mmio_r32(vc, VIDCC_MVS0C_GDSCR + 4));
	return false;
}

/* iris_vpu33_power_off_controller()'s end: "core" off, then disable_power -- the controller's domain, "iface". (Run 366:
 * the first copy of this left "core" switched on when it collapsed the domain, and the domain did not come up again
 * five seconds later: the controller's logic waits for a clock its source, in STANDBY, does not give. Linux's order --
 * the clock first -- is kept.) */
static void
iris_off_controller_domain(bool core_side_off __unused)
{
	vm_offset_t vc = g_iris.vidcc, gcc = g_iris.gcc;

	iris_step("the controller's clock, its domain, and the decoder's bus clock");
	iris_branch_off(vc, VIDCC_MVS0C_CBCR, "off: videocc mvs0c (\"core\")");
	/* (with the last of its branches off, Linux's clk_rcg2_shared_disable() parks the core clock's source at the crystal,
	 * and the clock tree's being disabled takes PLL0 to STANDBY: both before the domain is collapsed) */
	iris_source_park();
	if (g_iris.pll_was_off && iris_pll_is_on()) {
		iris_pll_standby();
		iris_say("off: PLL0 is in STANDBY again (mode %#x)\n", mmio_r32(vc, VIDCC_PLL0_MODE));
	}
	if (!iris_gdsc_off(vc, VIDCC_MVS0C_GDSCR, "mvs0c")) {
		iris_say("off: THE CONTROLLER'S DOMAIN IS NOT CONFIRMED OFF\n");
	}
	if (!g_iris.gcc_axi0_as_found) {
		iris_branch_off(gcc, GCC_VIDEO_AXI0_CBCR, "off: gcc video axi0 (\"iface\")");
	}
}

/*
 * iris_vpu_power_off() for the VPU 3.3, in Linux's order: the core's side, the controller's, the controller's clock and
 * its domain; then what the clock controller's driver does not (PLL0 to STANDBY, the SoC's gates) -- the gates and the
 * votes only on the way back (iris_rails(0)).
 */
static void
iris_power_off(bool *stopped)
{
	bool core_side = g_iris.reached >= IRIS_HW_CLOCKS;

	if (core_side) {
		iris_off_core(stopped);
		iris_off_controller();
	}
	if (g_iris.reached >= IRIS_HW_BUS) {
		iris_off_controller_domain(core_side);
		/* what the clock controller's driver keeps on for its own registers (the bus clocks) stays on, as Linux leaves it */
		static const uint32_t gates[2] = { GCC_VIDEO_AHB_CBCR, GCC_VIDEO_XO_CBCR };
		static const char *const gate_names[2] = { "off: gcc video ahb", "off: gcc video xo" };
		for (uint32_t g = 0; g < 2; g++) {
			if (!g_iris.gcc_gates_as_found[g]) {
				iris_branch_off(g_iris.gcc, gates[g], gate_names[g]);
			}
		}
	}
	if (*stopped) {
		/* the firmware in reset and the domains confirmed off: nothing of the decoder's can reach a memory any more */
		g_iris.dma_shutdown_unconfirmed = false;
	}
	g_iris.reached = 0;
}

/*
 * The two rails at the end of the put-away: given back only with iris_rails_back=1 (the comment above the
 * argument: no run that gave them back came to the loader). Without it they stay as the stock holds them from its
 * own boot, and as every run that came back left them. False only when they were to be given back and were not.
 */
static bool
iris_rails_return(void)
{
	if (!g_iris.rails_voted) {
		return true;
	}
	if (!iris_rails_back) {
		iris_say("return: the two rails are LEFT VOTED, as the stock holds them from its own boot (iris_rails_back=0)\n");
		return true;
	}
	return iris_rails(0, true);
}

void
hakios_iris_quiesce(void)
{
	bool kept = false, stopped = true;

	if (g_iris.put_away) {
		iris_say("return: the decoder was put away already, while the system still ran\n");
		return;
	}
	if (!g_iris.rails_voted && !g_iris.smmu_owned && g_iris.reached == 0) {
		return;
	}
	/*
	 * Other CPUs are stopped and interrupts are off: nothing of the kernel's that sleeps or takes the decoder's mutex
	 * from here on. TrustZone's gate and the logs are safe (board/scm.h, board/log.h).
	 */
	if (g_iris.pas_shutdown_required || g_iris.pas_authed) {
		g_iris.dma_shutdown_unconfirmed = true;
		if (iris_pas_call(PAS_SHUTDOWN, SCM_ONE_VALUE, 0, 0)) {
			g_iris.pas_shutdown_required = false;
			g_iris.pas_authed = false;
			iris_say("return: TrustZone shut the decoder's firmware down\n");
		} else {
			iris_say("return: THE FIRMWARE IS NOT CONFIRMED STOPPED\n");
			kept = true;
			stopped = false;
		}
	}
	if (!iris_smmu_return_quiesce()) {
		iris_say("return: the SMMU's context is not confirmed switched off\n");
		kept = true;
	}
	g_iris.hw_ready = false;
	iris_say("return: how far this boot brought the decoder (%u), what is put away (%d)\n", g_iris.reached, iris_quiesce_mode);
	if (iris_quiesce_mode == IRIS_QUIESCE_NOTHING) {
		iris_say("return: the decoder's clocks, domains and votes are LEFT AS THEY ARE (iris_quiesce=0)\n");
	} else if (iris_quiesce_mode == IRIS_QUIESCE_BUS && g_iris.reached >= IRIS_HW_CLOCKS) {
		iris_say("return: the clocks and the domains are LEFT AS THEY ARE (iris_quiesce=1)\n");
		if (!iris_rails_return()) {
			kept = true;
		}
	} else {
		if (g_iris.pas_shutdown_required || g_iris.pas_authed) {
			/* the firmware still runs or may: its clocks and domains are not touched */
			iris_say("return: the decoder's clocks and domains are left as they are\n");
		} else {
			iris_power_off(&stopped);
		}
		if (!iris_rails_return()) {
			kept = true;
		}
		if (g_iris.dma_shutdown_unconfirmed) {
			iris_say("return: the decoder's DMA is not confirmed at an end\n");
			kept = true;
		}
	}
	g_iris.reached = 0;
	g_iris.put_away = !kept;
	iris_say("return: %s\n", kept ? "something of the decoder's is kept, and said above" : "the decoder is put away");
}
/*
 * The way back's put-away while the system runs (IRIS_IOC_CYCLE: irischeck cycle), then the steps from the bus on
 * again. Run 384 did not come back with the firmware started and the put-away at its default, and its log went with
 * the reset that followed; the cycle of iris_hw_ensure_ready() tries these writes with the firmware authenticated
 * only, never started. Here everything of the way back is done -- hakios_iris_quiesce() itself, at its fullest --
 * with each step said two seconds before it is made (slow, or iris_slow=1): the last line that reaches the host
 * names the step that does not end. True when the decoder is up again.
 */
static bool iris_steps(int32_t ladder, bool recover);

/*
 * A run's way out, the first part of it (hakios_iris_stop: the device's lock is held): the sessions open are answered
 * EIO from here on, and the decoder is put away by the way back's own function, as far as iris_quiesce says --
 * here, where the system still runs. Twice (runs 384 and 386) the kernel did not come back with the put-away made
 * on the way back itself, the other cores off and the interrupts masked; the same put-away while the system runs
 * came through every step (runs 385 and 386, the second with the interrupts masked), and its log reached the host.
 */
void
iris_hw_put_away_early(void)
{
	for (uint32_t i = 0; i < IRIS_MAX_SESSIONS; i++) {
		if (g_iris.sessions[i].active) {
			g_iris.sessions[i].error = EIO;      /* the sessions open are answered EIO from here on */
		}
	}
	if (g_iris.put_away || (!g_iris.rails_voted && !g_iris.smmu_owned && g_iris.reached == 0)) {
		return;
	}
	iris_say("the run's way out, while the system still runs: the decoder is put away (as iris_quiesce=%d says)\n",
	    iris_quiesce_mode);
	hakios_iris_quiesce();
}

bool
iris_hw_cycle(uint32_t slow)
{
	if (!g_iris.hw_ready || g_iris.ladder != IRIS_HW_ALL) {
		iris_say("the cycle: the decoder is not up (brought as far as step %u)\n", g_iris.reached);
		return false;
	}
	bool masked = (slow & 2u) != 0;
	int32_t was_slow = iris_slow, was_mode = iris_quiesce_mode;
	g_iris.hw_ready = false;
	iris_slow = slow ? 1 : 0;
	iris_quiesce_mode = IRIS_QUIESCE_ALL;
	iris_say("the cycle (asked while the system runs): in five seconds the decoder is put away as on the way back\n");
	iris_sleep_us(5000000);
	if (masked) {
		iris_say("the cycle: the interrupts are masked from here, as on the way back\n");
		(void)ml_set_interrupts_enabled(false);
	}
	hakios_iris_quiesce();
	if (masked) {
		ml_set_interrupts_enabled(true);
		iris_say("the cycle: the interrupts are taken again\n");
	}
	iris_quiesce_mode = was_mode;
	iris_say("the cycle: put away; in five seconds up again, as far as step %d\n", g_iris.ladder);
	iris_sleep_us(5000000);
	if (!iris_steps(g_iris.ladder, false)) {
		iris_say("the cycle: the decoder did not come up again\n");
		iris_slow = was_slow;
		return false;
	}
	if (!iris_boot_controller()) {
		iris_say("the cycle: the firmware did not start again\n");
		iris_slow = was_slow;
		return false;
	}
	g_iris.hw_ready = true;
	g_iris.put_away = false;
	g_iris.reached = IRIS_HW_ALL;
	iris_slow = was_slow;
	iris_say("the cycle is over: the decoder is up again\n");
	return true;
}

/*
 * The steps from the bus on, as far as `ladder` asks (the mappings are made): each says what it wrote.
 */
static bool
iris_steps(int32_t ladder, bool recover)
{
	if (!iris_bus_on(recover)) {
		iris_say("step %d (the bus) failed: the decoder is left as it is now\n", ladder);
		return false;
	}
	if (ladder >= IRIS_HW_CLOCKS && !iris_clocks_on()) {
		iris_say("step %d (the clocks) failed: the decoder is left as it is now\n", ladder);
		return false;
	}
	if (ladder >= IRIS_HW_SMMU) {
		iris_say("step %d: the SMMU\n", ladder);
		if (!iris_smmu_setup()) {
			iris_say("step %d (the SMMU) failed: the decoder is left as it is now\n", ladder);
			return false;
		}
	}
	if (ladder >= IRIS_HW_FIRMWARE) {
		iris_say("step %d: the firmware\n", ladder);
		if (!iris_pas_authenticate()) {
			iris_say("step %d (the firmware) failed: the decoder is left as it is now\n", ladder);
			return false;
		}
	}
	return true;
}

/*
 * (2026-12-18, the Alldocube U880) After the firmware's error: the decoder was up to its last step and the firmware answered a
 * system error (iris_protocol_fault(): hw_ready false, the sessions' in error) -- an AV1 picture its parser cannot read
 * (752) --, and until now every session asked for afterwards was refused to the end of the run. Here, asked by the next
 * session: the dead firmware's sessions let go (iris_abandon_dead_sessions()), the decoder put away as on the way back to
 * the loader and brought up again, with iris_hw_cycle()'s steps and without its pauses. Refused as before: a bring-up that
 * failed at this boot's start (reached is not the last step), the put-away on the way out, a reviving that failed once, and
 * the ninth in a run.
 */
bool
iris_hw_revive(void)
{
	if (g_iris.put_away || g_iris.reached != IRIS_HW_ALL || g_iris.revive_failed || g_iris.revives >= IRIS_REVIVES_MOST) {
		return false;
	}
	g_iris.revives++;
	uint32_t let = iris_abandon_dead_sessions();
	int32_t was_mode = iris_quiesce_mode;

	iris_say("the firmware's error: %u session%s let go; the decoder is put away as on the way back, and up again at once "
	    "(the %u. time in this run)\n", let, let == 1u ? "" : "s", g_iris.revives);
	iris_quiesce_mode = IRIS_QUIESCE_ALL;
	hakios_iris_quiesce();
	iris_quiesce_mode = was_mode;
	if (g_iris.put_away && iris_steps(IRIS_HW_ALL, false) && iris_boot_controller()) {
		g_iris.hw_ready = true;
		g_iris.put_away = false;
		g_iris.reached = IRIS_HW_ALL;
		iris_say("the decoder is up again after the firmware's error\n");
		return true;
	}
	g_iris.revive_failed = true;
	iris_say("the firmware's error: the decoder did not come up again: nothing more is decoded in this boot\n");
	return false;
}

bool
iris_hw_ensure_ready(void)
{
	static bool args_read;
	int32_t asked = IRIS_HW_ALL, n = 0;
	uint32_t from_boot = 0;

	if (g_iris.hw_ready) {
		return true;
	}
	if (g_iris.hw_attempted) {
		return iris_hw_revive();    /* (2026-12-18: the firmware's error is not the end of the decoder for the run) */
	}
	if (!args_read) {
		args_read = true;
		if (PE_parse_boot_argn("iris_hw", &from_boot, sizeof(from_boot))) {
			asked = (int32_t)from_boot;         /* (the number as the argument gives it: -1 arrives as 0xffffffff) */
		}
		if (asked > IRIS_HW_ALL) {
			asked = IRIS_HW_ALL;
		}
		g_iris.ladder = asked;
		if (PE_parse_boot_argn("iris_quiesce", &n, sizeof(n)) && n >= IRIS_QUIESCE_NOTHING && n <= IRIS_QUIESCE_ALL) {
			iris_quiesce_mode = n;
		}
		if (PE_parse_boot_argn("iris_cycle", &n, sizeof(n))) {
			iris_cycle = n;
		}
		if (PE_parse_boot_argn("iris_slow", &n, sizeof(n))) {
			iris_slow = n;
		}
		if (PE_parse_boot_argn("iris_rails_back", &n, sizeof(n))) {
			iris_rails_back = n;
		}
	}
	if (g_iris.ladder == IRIS_HW_OFF) {
		g_iris.hw_attempted = true;
		iris_say("hardware decode is off in this boot (boot-arg iris_hw=0)\n");
		return false;
	}
	if (g_iris.ladder == IRIS_HW_LOOK) {
		g_iris.hw_attempted = true;
		iris_say("a look, reads only (boot-arg iris_hw=-1): firmware=%u\n", (unsigned)iris_hw_probe_firmware());
		if (g_iris.gcc == 0) {
			g_iris.gcc = ml_io_map(IRIS_GCC_PHYS, IRIS_GCC_SIZE);
		}
		if (g_iris.gcc != 0) {
			iris_show_gcc("as found");
		}
		/* the domains' registers only: the clock controller's others are read once its own domain is up */
		if (g_iris.vidcc == 0) {
			g_iris.vidcc = ml_io_map(IRIS_VIDCC_PHYS, IRIS_VIDCC_SIZE);
		}
		if (g_iris.vidcc != 0) {
			iris_say("videocc as found: controller gdscr %#x cfg %#x; core gdscr %#x cfg %#x\n",
			    mmio_r32(g_iris.vidcc, VIDCC_MVS0C_GDSCR), mmio_r32(g_iris.vidcc, VIDCC_MVS0C_GDSCR + 4),
			    mmio_r32(g_iris.vidcc, VIDCC_MVS0_GDSCR), mmio_r32(g_iris.vidcc, VIDCC_MVS0_GDSCR + 4));
		}
		if (g_iris.smmu == 0) {
			g_iris.smmu = ml_io_map(IRIS_APPS_SMMU_PHYS, IRIS_APPS_SMMU_SIZE);
		}
		if (g_iris.smmu != 0) {
			uint32_t idr0 = mmio_r32(g_iris.smmu, IRIS_SMMU_IDR0), idr1 = mmio_r32(g_iris.smmu, IRIS_SMMU_IDR1);

			if (idr0 != ~0u && idr1 != ~0u) {
				iris_show_smmu(idr0, idr1, (idr1 >> 31) ? 0x10000u : 0x1000u, 2u << ((idr1 >> 28) & 7u), idr0 & 0xffu,
				    idr1 & 0xffu);
			}
		}
		iris_say("the look is over: nothing was written\n");
		return false;
	}
	if (!iris_hw_probe_firmware()) {
		g_iris.hw_attempted = true;
		return false;
	}

	g_iris.hw_attempted = true;
	iris_say("bringing the decoder up, as far as step %d of this boot (cycle=%d, slow=%d, quiesce=%d, rails back=%d)\n",
	    g_iris.ladder, iris_cycle, iris_slow, iris_quiesce_mode, iris_rails_back);
	if (g_iris.gcc == 0) {
		g_iris.gcc = ml_io_map(IRIS_GCC_PHYS, IRIS_GCC_SIZE);
	}
	if (g_iris.vidcc == 0) {
		g_iris.vidcc = ml_io_map(IRIS_VIDCC_PHYS, IRIS_VIDCC_SIZE);
	}
	if (g_iris.mmio == 0) {
		g_iris.mmio = ml_io_map(IRIS_MMIO_PHYS, IRIS_MMIO_SIZE);
	}
	if (g_iris.gcc == 0 || g_iris.vidcc == 0 || g_iris.mmio == 0) {
		iris_say("mapping failed gcc=%u vidcc=%u decoder=%u\n", (unsigned)(g_iris.gcc != 0), (unsigned)(g_iris.vidcc != 0),
		    (unsigned)(g_iris.mmio != 0));
		return false;
	}
	if (!iris_steps(g_iris.ladder, false)) {
		return false;
	}
	if (iris_cycle) {
		/* the way back's writes, tried while the system runs and its log still leaves: put away, then up again */
		iris_say("the cycle (iris_cycle=%d): in five seconds the decoder is put away as on the way back to the loader\n", iris_cycle);
		iris_sleep_us(5000000);
		bool stopped = true;
		if (g_iris.pas_authed || g_iris.pas_shutdown_required) {
			g_iris.dma_shutdown_unconfirmed = true;
			if (iris_pas_call(PAS_SHUTDOWN, SCM_ONE_VALUE, 0, 0)) {
				g_iris.pas_shutdown_required = false;
				g_iris.pas_authed = false;
				iris_say("the cycle: TrustZone shut the decoder's firmware down\n");
			} else {
				stopped = false;
			}
		}
		if (stopped) {
			iris_power_off(&stopped);
			iris_say("the cycle: put away; in five seconds up again, as far as step %d\n", g_iris.ladder);
			iris_sleep_us(5000000);
			if (!iris_steps(g_iris.ladder, iris_cycle >= 2)) {
				iris_say("the cycle: the decoder did not come up again\n");
				return false;
			}
			iris_say("the cycle is over: the decoder is up again\n");
		} else {
			iris_say("the cycle: the firmware is not confirmed stopped: nothing else is touched\n");
			return false;
		}
	}
	if (g_iris.ladder < IRIS_HW_ALL) {
		iris_say("stopped after step %d, as iris_hw=%d asks: the decoder is not brought up in this boot\n", g_iris.reached,
		    g_iris.ladder);
		return false;
	}
	iris_say("step %d: the firmware started\n", g_iris.ladder);
	if (!iris_boot_controller()) {
		iris_say("the firmware did not start: the decoder is left as it is now\n");
		return false;
	}

	g_iris.hw_ready = true;
	g_iris.put_away = false;
	g_iris.reached = IRIS_HW_ALL;
	iris_say("the decoder is up: VPU 3.3, HFI Gen2 ready\n");
	return true;
}

