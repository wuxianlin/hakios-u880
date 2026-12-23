// SPDX-License-Identifier: MIT
//! Upstream's `XnuAdrenoBackend`, as it is, over the port's transport and the port's model of its kernel.

use std::sync::Arc;

use backend_hakios_adreno7::abi::{method, params_flags};
use backend_hakios_adreno7::fake::{BufferKind, FakeKernel, FIRST_CONNECT};
use backend_hakios_adreno7::registry;
use backend_hakios_adreno7::HakiosTransport;
use backend_xnu_adreno::{XnuAdrenoBackend, XnuAdrenoError};
use metal_plan::{GpuBackendPrimitives, ResourceAllocRequest};
use native_metal_schema::{
    BackendKind, CoherencyMode, ImageLayout, PixelFormat, ResourceKind,
};

struct Fixture {
    kernel: Arc<FakeKernel>,
    backend: XnuAdrenoBackend<HakiosTransport>,
    connect: u32,
}

fn connected(tag: u32) -> Fixture {
    let kernel = FakeKernel::new();
    let connect = FIRST_CONNECT + 0x100 + tag * 16;
    kernel.attach(connect).expect("the model answers as the kernel does");
    let transport = HakiosTransport::from_connect(connect).unwrap();
    let backend = XnuAdrenoBackend::new(transport, 1).expect("upstream's backend opens on it");
    Fixture { kernel, backend, connect }
}

fn request(kind: u16, bytes: u64) -> ResourceAllocRequest {
    ResourceAllocRequest {
        kind,
        size_bytes: bytes,
        align_bytes: 4096,
        layout: ImageLayout::Linear as u16,
        pixel_format: PixelFormat::None as u16,
        width: 0,
        height: 0,
        stride_bytes: 0,
        visibility: native_metal_schema::NmVisibilityContract {
            coherency_mode: CoherencyMode::NonCoherent as u32,
            cpu_access_mask: 3,
            gpu_access_mask: 3,
            capability_flags: 0,
        },
        external_handle: None,
    }
}

const NOP_IB: [u32; 2] = [0x7010_0001, 0];

/// A page of the caller's, aligned as the kernel asks.
#[repr(align(4096))]
#[derive(Clone, Copy)]
struct Page([u8; 4096]);

#[test]
fn upstream_opens_on_the_kernel_and_is_told_the_chip_and_what_is_not_offered() {
    let f = connected(1);
    let info = f.backend.device_info();
    assert_eq!(info.chip_id, 0x4303_0b00, "the kernel's chip: upstream's A732 profile (patch 0002) lets it through");
    assert_eq!(info.gmem_bytes, 0x0018_0000);
    assert_eq!(info.ubwc_swizzle, 6);
    let params = f.backend.params();
    assert_eq!(params.abi_version, 2);
    assert_eq!(params.flags, params_flags::HOST_IMPORT);
    assert!(!f.backend.owned_is_coherent(), "write-combined buffers: upstream keeps the processor's cache itself");
    assert!(!f.backend.status_page_active(), "no shared status page: every completion is asked of the kernel");
    assert_eq!(f.backend.queue_id(), 1, "MSM_SUBMITQUEUE_NEW's first id");
    assert_eq!(f.backend.backend_kind(), BackendKind::XnuAdreno);
    assert!(f.backend.transport().wait_fence_handle().is_some());
    assert!(f.backend.transport().is_mailbox() == false);
}

#[test]
fn an_owned_buffer_is_the_kernels_and_upstream_sees_its_address() {
    let mut f = connected(2);
    let bo = f.backend.allocate_or_import(&request(ResourceKind::Buffer as u16, 3 * 4096)).unwrap();
    assert_eq!(bo.gpu_addr.va, 0x5000_0000, "the address the kernel gave, through BO_MAP's reply");
    assert_eq!(f.kernel.buffer(1), Some((0x5000_0000, 3 * 4096, BufferKind::Owned)));
    f.backend.write_bo(bo.token, 8, b"HELLO_A732").unwrap();
    assert_eq!(&f.backend.read_bo(bo.token, 8, 10).unwrap(), b"HELLO_A732");
    f.backend.make_gpu_visible(bo.token).unwrap();
    assert_eq!(f.backend.cpu_clean_count, 1, "not coherent: the processor's cache is cleaned before the core reads");
    f.backend.make_cpu_visible(bo.token).unwrap();
    assert_eq!(f.backend.cpu_invalidate_count, 1);
    f.backend.free_bo(bo.token).unwrap();
    assert_eq!(f.kernel.live_buffers(), 0);
    assert!(f.backend.free_bo(bo.token).is_err(), "given back once");
}

#[test]
fn submissions_are_the_kernels_and_the_command_streams_live_in_its_ring_buffer() {
    let mut f = connected(3);
    // Upstream's first submit makes itself a 4 MiB ring of its own (BO_ALLOC + BO_MAP + BO_CPU_MAP) and lays every
    // command stream of every later submit in it: the kernel sees one buffer, named read, and the offsets in it.
    let fence = f.backend.submit_ibs(&[&NOP_IB, &NOP_IB], None, 1_000_000_000).unwrap();
    assert_eq!(fence.backend_kind, BackendKind::XnuAdreno as u32);
    assert_eq!(fence.value, 1);
    let taken = f.kernel.last_submit().unwrap();
    assert_eq!(taken.bos.len(), 1);
    assert_eq!(taken.bos[0].flags, backend_hakios_adreno7::protocol::MSM_SUBMIT_BO_READ);
    assert_eq!(taken.cmds.len(), 2);
    assert_ne!(taken.cmds[0].submit_offset, taken.cmds[1].submit_offset);
    assert_eq!(taken.cmds[0].size, 8);
    let ring = f.kernel.buffer(taken.bos[0].handle).unwrap();
    assert_eq!(ring.1, 4 << 20, "the 4 MiB ring arena");
    assert!(f.backend.pm4_ring_hits >= 1);
    // The ring's span is upstream's until the fence is retired; no IB buffer of its own is made while the ring is.
    assert!(f.backend.wait(fence, 1_000_000_000).unwrap());
    assert_eq!(f.backend.pending_ib_count(), 1, "the ring's span in flight");
    f.backend.retire(fence).unwrap();
    assert_eq!(f.backend.pending_ib_count(), 0);
    assert_eq!(f.kernel.live_buffers(), 1, "the ring alone");
    let stats = registry::stats_of(&f.backend.transport().conn().unwrap());
    assert_eq!((stats.submits, stats.scoped_submits, stats.scoped_refused), (1, 0, 0));
    drop(f);
}

#[test]
#[ignore = "reads NM_V2_DISABLE_PM4_RING=1 when the backend is made: `cargo test -p hakios-adreno7-integration -- --ignored`"]
fn without_the_ring_the_ibs_are_buffers_of_their_own_and_come_back_to_a_pool() {
    // (run with NM_V2_DISABLE_PM4_RING=1: upstream reads it when the backend is made -- `cargo test -- --ignored`)
    let mut f = connected(4);
    assert_eq!(std::env::var("NM_V2_DISABLE_PM4_RING").as_deref(), Ok("1"));
    let fence = f.backend.submit_ibs(&[&NOP_IB], None, 1_000_000_000).unwrap();
    let taken = f.kernel.last_submit().unwrap();
    assert_eq!(f.kernel.buffer(taken.bos[0].handle).unwrap().1, 16 * 1024, "a 16 KiB bucket of upstream's pool");
    assert_eq!(f.backend.pending_ib_count(), 1);
    assert!(f.backend.wait(fence, 1_000_000_000).unwrap());
    f.backend.retire(fence).unwrap();
    assert_eq!(f.backend.pending_ib_count(), 0);
    assert_eq!(f.backend.pooled_ib_count(), 1, "kept for the next submit, its kernel buffer still open");
    assert_eq!(f.kernel.live_buffers(), 1);
    f.backend.purge_ib_pool();
    assert_eq!(f.kernel.live_buffers(), 0, "and given back to the kernel with the pool");
}

#[test]
fn a_pass_that_writes_into_an_iosurface_names_it_to_the_kernel_and_the_kernel_marks_it_drawn() {
    let mut f = connected(5);
    let mut pages = Box::new([Page([0u8; 4096]); 2]);
    let base = pages.as_mut_ptr() as u64;
    assert_eq!(base & 0xfff, 0, "the allocator's: page-aligned pages");
    f.kernel.add_surface(4242, 320, 240, 1280);
    registry::note_iosurface(base, 8192, 4242);
    let target = f.backend.allocate_or_import(&ResourceAllocRequest {
        kind: ResourceKind::ExternalIoSurface as u16,
        external_handle: Some(base),
        ..request(ResourceKind::ExternalIoSurface as u16, 8192)
    })
    .unwrap();
    assert_eq!(f.kernel.surface_handle(4242), Some(1), "HAKIOS_SURFACE by the id the frontend gave");
    assert_eq!(f.kernel.buffer(1).map(|b| b.2), Some(BufferKind::Surface(4242)));
    let fence = f.backend.submit_ibs_scoped(&[&NOP_IB], &[(target.token, true)], None, 1_000_000_000).unwrap();
    let taken = f.kernel.last_submit().unwrap();
    assert_eq!(taken.bos.last().unwrap().flags, backend_hakios_adreno7::protocol::MSM_SUBMIT_BO_READ | backend_hakios_adreno7::protocol::MSM_SUBMIT_BO_WRITE);
    assert_eq!(f.kernel.drawn(4242), Some(1), "what the display waits on before it shows the surface");
    assert!(f.backend.wait(fence, 1_000_000_000).unwrap());
    assert_eq!(registry::stats_of(&f.backend.transport().conn().unwrap()).scoped_submits, 1);
    // Host memory nobody named an IOSurface (a buffer made over the program's own memory): the caller's pages.
    let mut other_pages = Box::new(Page([0u8; 4096]));
    let other = other_pages.0.as_mut_ptr() as u64;
    assert_ne!(other, base);
    let plain = f.backend.allocate_or_import(&ResourceAllocRequest {
        kind: ResourceKind::Buffer as u16,
        external_handle: Some(other),
        ..request(ResourceKind::Buffer as u16, 4096)
    })
    .unwrap();
    assert_ne!(plain.token.id, target.token.id);
    assert_eq!(f.kernel.handles_of_kind(BufferKind::User).len(), 1, "a buffer of the caller's pages, its own");
    assert_eq!(f.kernel.handles_of_kind(BufferKind::Surface(4242)).len(), 1);
    drop(other_pages);
    drop(pages);
}

#[test]
fn a_wait_that_runs_out_is_a_timeout_in_upstreams_terms_and_a_recovery_a_fault() {
    let mut f = connected(6);
    f.kernel.set_auto_complete(false);
    let fence = f.backend.submit_ibs(&[&NOP_IB], None, 1_000_000_000).unwrap();
    assert!(matches!(
        f.backend.wait(fence, 0),
        Err(XnuAdrenoError::IoKitError { method: method::WAIT_FENCE, status }) if status == (0xe000_02d6u32 as i32)
    ));
    f.kernel.complete_to(1);
    assert!(f.backend.wait(fence, 1_000_000_000).unwrap());
    // The kernel recovers the core: upstream reads the count and calls it what it is.
    f.kernel.recover();
    assert!(matches!(f.backend.poll_status(), Err(XnuAdrenoError::GpuFault { faults_before: 0, faults_after: 1 })));
    assert_eq!(f.backend.address_space_generation(), 2);
}

#[test]
fn dropped_the_backend_closes_its_queue_its_buffers_and_the_connection() {
    let kernel = FakeKernel::new();
    let connect = FIRST_CONNECT + 0x200;
    kernel.attach(connect).unwrap();
    let connect2 = connect;
    let transport = HakiosTransport::from_connect(connect).unwrap();
    let mut backend = XnuAdrenoBackend::new(transport, 1).unwrap();
    let bo = backend.allocate_or_import(&request(ResourceKind::Buffer as u16, 65536)).unwrap();
    let fence = backend.submit_ibs(&[&NOP_IB], None, 1_000_000_000).unwrap();
    assert!(backend.wait(fence, 1_000_000_000).unwrap());
    drop(bo);
    drop(backend);
    assert_eq!(kernel.live_buffers(), 0);
    assert!(registry::get(connect2).is_none(), "the connection is closed with the transport");
}

#[test]
fn a_kernel_refusal_at_submit_is_upstream_s_error_and_nothing_is_given_twice() {
    let mut f = connected(7);
    f.kernel.fail_next(backend_hakios_adreno7::protocol::MSM_GEM_SUBMIT, backend_hakios_adreno7::protocol::K_IORETURN_NO_MEMORY);
    let err = f.backend.submit_ibs(&[&NOP_IB], None, 1_000_000_000).unwrap_err();
    assert!(matches!(err, XnuAdrenoError::IoKitError { method: method::SUBMIT, status } if status == backend_hakios_adreno7::protocol::K_IORETURN_NO_MEMORY));
    assert_eq!(f.kernel.submits().len(), 0);
    let fence = f.backend.submit_ibs(&[&NOP_IB], None, 1_000_000_000).unwrap();
    assert_eq!(fence.value, 1, "the next submit is the kernel's first");
}
