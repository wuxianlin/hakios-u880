// SPDX-License-Identifier: MIT
// hakios-u880: the Adreno 732 (0x43030b00) as `cpp/pm4-a740` is told of it (patch 0002-adreno-732-profile.patch).
//
// Nothing here is the hardware's word: the numbers are Mesa's for the FD735 (`freedreno_devices.py`: `num_ccu = 3`,
// the raw magic registers; `fd6_gmem_cache.h`: the CCU layout) and Linux's (`a7xx_catalog.c`: `gmem = SZ_1M +
// SZ_512K`), and these tests say that they reach the wire: the tile plan's budget, the CCU offsets of a sysmem pass,
// the five static registers the 732 has of its own. The rendering policy is not tested here: the 732 takes the 740's
// (`nm_pm4_is_a740_family`), which upstream's own tests cover.
//
// Built and run by tools/gpu/native-metal/build.sh (`a732-profile-test`) beside upstream's tests.

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "native_metal/command_batch.h"
#include "pm4_a740/gmem_a740.h"
#include "pm4_a740/ib_writer.hpp"

// The last value written to `reg` by PKT4 or CP_CONTEXT_REG_BUNCH (as upstream's pm4_a740_test.cpp reads a stream).
static bool last_reg_value(const std::vector<uint32_t> &words, uint32_t reg, uint32_t *out) {
    bool found = false;
    for (size_t i = 0; i < words.size();) {
        const uint32_t hdr = words[i];
        if ((hdr >> 28u) == 4u) {
            const uint32_t base = (hdr >> 8u) & 0x3FFFFu;
            const uint32_t cnt = hdr & 0x7Fu;
            for (uint32_t k = 0; k < cnt; ++k) {
                if (base + k == reg) { *out = words[i + 1u + k]; found = true; }
            }
            i += 1u + cnt;
        } else if ((hdr >> 28u) == 7u) {
            const uint32_t cnt = hdr & 0x7FFFu;
            if (((hdr >> 16u) & 0x7Fu) == CP_CONTEXT_REG_BUNCH) {
                for (uint32_t k = 0; k + 1u < cnt; k += 2u) {
                    if (words[i + 1u + k] == reg) { *out = words[i + 2u + k]; found = true; }
                }
            }
            i += 1u + cnt;
        } else {
            break;
        }
    }
    return found;
}

static NmResourceDescriptor make_res(uint64_t id, uint16_t kind, uint64_t va, uint64_t size, uint64_t as_gen) {
    NmResourceDescriptor d{};
    d.token.id = id;
    d.token.generation = 1;
    d.token.kind = kind;
    d.gpu_addr.va = va;
    d.gpu_addr.address_space_generation = as_gen;
    d.gpu_addr.size_bytes = size;
    d.gpu_addr.align_bytes = 4096;
    d.visibility.coherency_mode = NM_COHERENCY_OWNED_COHERENT;
    d.visibility.cpu_access_mask = 3;
    d.visibility.gpu_access_mask = 3;
    d.layout = NM_LAYOUT_LINEAR;
    return d;
}

// A sysmem pass over a 512x512 BGRA8 target with a tiled depth buffer, as upstream's layer-1 test builds one.
static NmRenderPassBeginPayload sysmem_pass(uint64_t color_va, uint64_t depth_va, uint32_t w, uint32_t h) {
    NmRenderPassBeginPayload rp{};
    rp.render_mode = NM_RENDER_MODE_SYSMEM;
    rp.color_count = 1;
    rp.has_depth_stencil = 0;
    rp.sample_count = 1;
    rp.render_width = w;
    rp.render_height = h;
    rp.colors[0].va = color_va;
    rp.colors[0].size_bytes = static_cast<uint64_t>(w) * 4u * h;
    rp.colors[0].width = w;
    rp.colors[0].height = h;
    rp.colors[0].stride_bytes = w * 4u;
    rp.colors[0].array_pitch_bytes = rp.colors[0].size_bytes;
    rp.colors[0].pixel_format = NM_FMT_BGRA8_UNORM;
    rp.colors[0].layout = NM_LAYOUT_LINEAR;
    rp.colors[0].load_action = NM_LOAD_ACTION_DONT_CARE;
    rp.colors[0].store_action = NM_STORE_ACTION_STORE;
    (void)depth_va;
    return rp;
}

static std::vector<uint32_t> emit_sysmem_begin(uint32_t chip, const NmRenderPassBeginPayload &rp) {
    nm::pm4::IbLimits lim{4096, 64, 128, 16};
    lim.chip_id = chip;
    nm::pm4::IbWriter w(lim);
    assert(w.ensure_budget(512, 0, 0, NM_IB_SEG_CONTAINS_RENDER_PASS) == NM_EMIT_OK);
    assert(w.is_a732() == (chip == NM_ADRENO732_CHIP_ID));
    assert(w.is_a740_family() == (chip != NM_ADRENO750_CHIP_ID));
    assert(nm::pm4::emit_sysmem_render_pass_begin_mrt(w, rp, nullptr, 0u, false) == NM_EMIT_OK);
    nm::pm4::SegmentedBatch sb{};
    assert(w.finish(sb) == NM_EMIT_OK);
    return sb.words;
}

static void test_the_numbers_themselves() {
    assert(NM_ADRENO732_CHIP_ID == 0x43030b00u);
    assert(NM_ADRENO732_GMEM_BYTES == 0x180000u);
    // Mesa fd6_gmem_cache.h for three CCUs: the color CCU of GMEM is 3 * 8 KiB under the top of GMEM; in sysmem the
    // color cache follows the depth cache, 3 * 256 KiB each.
    assert(nm_a740_gmem_usable_bytes_for_chip(NM_ADRENO732_CHIP_ID) == 0x17A000u);
    assert(nm_a740_gmem_color_ccu_offset_for_chip(NM_ADRENO732_CHIP_ID) == 0x17A000u);
    assert(nm_a740_sysmem_color_ccu_offset_for_chip(NM_ADRENO732_CHIP_ID) == 0xC0000u);
    // The 740's and the 750's are as they were.
    assert(nm_a740_gmem_usable_bytes_for_chip(NM_ADRENO740_CHIP_ID) == NM_A740_GMEM_USABLE_BYTES);
    assert(nm_a740_gmem_usable_bytes_for_chip(NM_ADRENO750_CHIP_ID) == NM_A750_GMEM_USABLE_BYTES);
    assert(nm_a740_gmem_color_ccu_offset_for_chip(NM_ADRENO740_CHIP_ID) == NM_A740_GMEM_COLOR_CCU_OFFSET);
    assert(nm_a740_gmem_color_ccu_offset_for_chip(NM_ADRENO750_CHIP_ID) == NM_A750_GMEM_COLOR_CCU_OFFSET);
    assert(nm_a740_sysmem_color_ccu_offset_for_chip(NM_ADRENO740_CHIP_ID) == 0x180000u);
    // The 732 is of the 740's family, the 750 is not, and no chip named is the 740 (upstream's default).
    assert(nm::pm4::nm_pm4_is_a740_family(NM_ADRENO740_CHIP_ID));
    assert(nm::pm4::nm_pm4_is_a740_family(NM_ADRENO732_CHIP_ID));
    assert(nm::pm4::nm_pm4_is_a740_family(0u));
    assert(!nm::pm4::nm_pm4_is_a740_family(NM_ADRENO750_CHIP_ID));
    // The tile geometry is the 740's (Mesa FD735: tile_align 96x32, tile_max 2016x2032, 32 VSC pipes).
    assert(NM_A740_TILE_ALIGN_W == 96u && NM_A740_TILE_ALIGN_H == 32u);
    assert(NM_A740_TILE_MAX_W == 2016u && NM_A740_TILE_MAX_H == 2032u);
}

static void test_the_tiles_fit_the_window() {
    // 1920x1200, BGRA8 and a D32 depth: 8 bytes a pixel. On the 740 the window holds a 960x1024 tile in one; on the
    // 732, with half of it, the same pass needs more tiles, each inside the 732's window.
    NmRenderPassBeginPayload rp = sysmem_pass(0x100000000ull, 0, 1920, 1200);
    rp.render_mode = NM_RENDER_MODE_GMEM;
    rp.has_depth_stencil = 1;
    rp.depth_stencil.va = 0x100200000ull;
    rp.depth_stencil.size_bytes = 1920ull * 1200ull * 4u;
    rp.depth_stencil.width = 1920;
    rp.depth_stencil.height = 1200;
    rp.depth_stencil.stride_bytes = 1920 * 4u;
    rp.depth_stencil.array_pitch_bytes = rp.depth_stencil.size_bytes;
    rp.depth_stencil.pixel_format = NM_FMT_DEPTH32_FLOAT;
    rp.depth_stencil.layout = NM_LAYOUT_LINEAR;
    rp.depth_stencil.load_action = NM_LOAD_ACTION_DONT_CARE;
    rp.depth_stencil.store_action = NM_STORE_ACTION_DONT_CARE;
    NmA740GmemTilePlan plan732{};
    assert(nm_a740_plan_gmem_tiles_mrt_for_chip(NM_ADRENO732_CHIP_ID, &rp, nullptr, 0u, &plan732) == NM_EMIT_OK);
    NmA740GmemTilePlan plan740{};
    assert(nm_a740_plan_gmem_tiles_mrt_for_chip(NM_ADRENO740_CHIP_ID, &rp, nullptr, 0u, &plan740) == NM_EMIT_OK);
    assert(plan732.gmem_bytes_used <= NM_A732_GMEM_USABLE_BYTES);
    assert(plan740.gmem_bytes_used <= NM_A740_GMEM_USABLE_BYTES);
    assert(plan732.total_tiles > plan740.total_tiles);
    assert(plan732.bin_w <= NM_A740_TILE_MAX_W && plan732.bin_h <= NM_A740_TILE_MAX_H);
    assert(plan732.bin_w % NM_A740_TILE_ALIGN_W == 0u && plan732.bin_h % NM_A740_TILE_ALIGN_H == 0u);
    std::fprintf(stderr, "a732 profile: 1920x1200 BGRA8+D32: 740 %ux%u tiles of %ux%u (%u bytes), 732 %ux%u tiles of %ux%u (%u bytes)\n",
                plan740.tile_count_x, plan740.tile_count_y, plan740.bin_w, plan740.bin_h, plan740.gmem_bytes_used,
                plan732.tile_count_x, plan732.tile_count_y, plan732.bin_w, plan732.bin_h, plan732.gmem_bytes_used);
}

static void test_the_sysmem_ccu_on_the_wire() {
    const uint64_t gen = 1;
    (void)make_res(1, NM_RES_TEXTURE_2D, 0x100000000ull, 1920u * 1200u * 4u, gen);
    const NmRenderPassBeginPayload rp = sysmem_pass(0x100000000ull, 0, 1920, 1200);
    for (const uint32_t chip : {NM_ADRENO740_CHIP_ID, NM_ADRENO750_CHIP_ID, NM_ADRENO732_CHIP_ID}) {
        const std::vector<uint32_t> words = emit_sysmem_begin(chip, rp);
        const uint32_t reg = RB_CCU_CACHE_CNTL(A7XX, .dword = 0u).reg;
        const uint32_t want = RB_CCU_CACHE_CNTL(
            A7XX,
            .depth_offset_hi = 0,
            .color_offset_hi = 0,
            .depth_cache_size = CCU_CACHE_SIZE_FULL,
            .depth_offset = 0,
            .color_cache_size = CCU_CACHE_SIZE_FULL,
            .color_offset = nm_a740_sysmem_color_ccu_offset_for_chip(chip),
        ).value;
        uint32_t got = ~0u;
        assert(last_reg_value(words, reg, &got));
        assert(got == want);
    }
}

static void test_the_static_registers_on_the_wire() {
    const NmRenderPassBeginPayload rp = sysmem_pass(0x100000000ull, 0, 1920, 1200);
    const uint32_t chip732 = NM_ADRENO732_CHIP_ID;
    const uint32_t chip740 = NM_ADRENO740_CHIP_ID;
    struct Diff { const char *name; struct fd_reg_pair reg; uint32_t v732; uint32_t v740; };
    const Diff diffs[] = {
        {"UCHE_CACHE_WAYS", UCHE_CACHE_WAYS(A7XX, .dword = 0u), 0x00000000u, 0x00040004u},
        {"TPL1_DBG_ECO_CNTL1", A6XX_TPL1_DBG_ECO_CNTL1(.dword = 0u), 0x00040724u, 0x00000724u},
        {"SP_DBG_ECO_CNTL", A6XX_SP_DBG_ECO_CNTL(.dword = 0u), 0x10000000u, 0x10200000u},
        {"PC_UNKNOWN_9E24", PC_UNKNOWN_9E24(A7XX, .dword = 0u), 0x01585600u, 0x21585600u},
        {"RB_DBG_ECO_CNTL", A6XX_RB_DBG_ECO_CNTL(.dword = 0u), 0x00000001u, 0x00000000u},
    };
    struct Same { const char *name; struct fd_reg_pair reg; uint32_t v; };
    const Same sames[] = {
        // (as upstream writes it: the 740's and the 732's raw value, with `eolm_enable` set: bit 1)
        {"SP_CHICKEN_BITS", A6XX_SP_CHICKEN_BITS(.dword = 0u), A6XX_SP_CHICKEN_BITS(.eolm_enable = true, .dword = 0x10001400u).value},
        {"SP_CHICKEN_BITS_1", SP_CHICKEN_BITS_1(A7XX, .dword = 0u), 0x00400400u},
        {"SP_CHICKEN_BITS_2", SP_CHICKEN_BITS_2(A7XX, .dword = 0u), 0x00430800u},
        {"RB_CCU_DBG_ECO_CNTL", RB_CCU_DBG_ECO_CNTL(A7XX, .dword = 0u), 0x02080000u},
        {"VPC_DBG_ECO_CNTL", VPC_DBG_ECO_CNTL(A7XX, .dword = 0u), 0x02000000u},
        {"PC_MODE_CNTL", PC_MODE_CNTL(A7XX, .dword = 0u), 0x00001f1fu},
    };
    for (const uint32_t chip : {chip732, chip740}) {
        const std::vector<uint32_t> words = emit_sysmem_begin(chip, rp);
        for (const Diff &d : diffs) {
            uint32_t got = ~0u;
            assert(last_reg_value(words, d.reg.reg, &got));
            if (got != (chip == chip732 ? d.v732 : d.v740)) {
                std::fprintf(stderr, "a732 profile: chip %#x: %s is %#x on the wire, %#x expected\n", chip, d.name, got,
                             chip == chip732 ? d.v732 : d.v740);
            }
            assert(got == (chip == chip732 ? d.v732 : d.v740));
        }
        for (const Same &s : sames) {
            uint32_t got = ~0u;
            assert(last_reg_value(words, s.reg.reg, &got));
            if (got != s.v) {
                std::fprintf(stderr, "a732 profile: chip %#x: %s is %#x on the wire, %#x expected\n", chip, s.name, got, s.v);
            }
            assert(got == s.v);
        }
    }
}

int main() {
    test_the_numbers_themselves();
    test_the_tiles_fit_the_window();
    test_the_sysmem_ccu_on_the_wire();
    test_the_static_registers_on_the_wire();
    std::printf("a732 profile: PASS\n");
    return 0;
}
