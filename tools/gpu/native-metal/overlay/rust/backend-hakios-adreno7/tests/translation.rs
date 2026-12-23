// SPDX-License-Identifier: MIT
//! The translation against the model of the kernel, on a build host (`cargo test --features fake-kernel`).
//!
//! One test for each thing the module comment of `translate.rs` decides, and for each way the kernel can refuse.
#![cfg(feature = "fake-kernel")]

use std::sync::Arc;
use std::time::{Duration, Instant};

use backend_hakios_adreno7::abi::{
    self as wire, method, params_flags, AbiWirePod, NativeAdrenoAbiBoAlloc, NativeAdrenoAbiBoAllocReply,
    NativeAdrenoAbiBoCpuMap, NativeAdrenoAbiBoCpuMapReply, NativeAdrenoAbiBoCpuUnmap, NativeAdrenoAbiBoFree,
    NativeAdrenoAbiBoImport, NativeAdrenoAbiBoMap, NativeAdrenoAbiBoMapReply, NativeAdrenoAbiDeviceInfo,
    NativeAdrenoAbiMetadata, NativeAdrenoAbiParams, NativeAdrenoAbiPriority, NativeAdrenoAbiQueue,
    NativeAdrenoAbiQueueReply, NativeAdrenoAbiStatus, NativeAdrenoAbiSubmit, NativeAdrenoAbiSubmitBuffer,
    NativeAdrenoAbiSubmitReply, NativeAdrenoAbiSubmitScoped, NativeAdrenoAbiTimestamp, NATIVE_ADRENO_SUBMIT_SCOPED_IMPORTS,
};
use backend_hakios_adreno7::fake::{BufferKind, FakeKernel, FIRST_CONNECT};
use backend_hakios_adreno7::protocol::*;
use backend_hakios_adreno7::registry;
use backend_hakios_adreno7::{transport, translate, Conn, Error, HakiosTransport, Status};

/// A connection to a fresh model, under a `connect` of its own (the tests run in parallel).
struct Fixture {
    kernel: Arc<FakeKernel>,
    conn: Arc<Conn>,
    _transport: HakiosTransport,
    connect: u32,
}

fn connected(tag: u32) -> Fixture {
    let kernel = FakeKernel::new();
    let connect = FIRST_CONNECT + tag * 16;
    let conn = kernel.attach(connect).expect("the model answers as the kernel does");
    let transport = HakiosTransport::from_connect(connect).unwrap();
    Fixture { kernel, conn, _transport: transport, connect }
}

/// An ABI call with a request and a reply.
fn call<T: AbiWirePod, R: Default + AbiWirePod>(conn: &Arc<Conn>, m: u32, req: &T) -> Result<R, Error> {
    let mut reply = R::default();
    let mut bytes = wire::as_bytes_mut(&mut reply).to_vec();
    translate::call(conn, m, wire::as_bytes(req), &mut bytes)?;
    wire::as_bytes_mut(&mut reply).copy_from_slice(&bytes);
    Ok(reply)
}

/// An ABI call with a request and no reply (`BO_FREE`, `BO_CPU_UNMAP`, `SET_PRIORITY`, `CLOSE_QUEUE`).
fn send<T: AbiWirePod>(conn: &Arc<Conn>, m: u32, req: &T) -> Result<(), Error> {
    translate::call(conn, m, wire::as_bytes(req), &mut []).map(|_| ())
}

/// An ABI call with no request.
fn ask<R: Default + AbiWirePod>(conn: &Arc<Conn>, m: u32) -> Result<R, Error> {
    let mut reply = R::default();
    let mut bytes = wire::as_bytes_mut(&mut reply).to_vec();
    translate::call(conn, m, &[], &mut bytes)?;
    wire::as_bytes_mut(&mut reply).copy_from_slice(&bytes);
    Ok(reply)
}

/// An owned buffer of `pages` pages, mapped: its handle, the kernel's GPU address, and its CPU mapping.
struct Owned {
    handle: u32,
    iova: u64,
    ptr: *mut u8,
    len: usize,
}

fn owned(f: &Fixture, pages: u64) -> Owned {
    let made: NativeAdrenoAbiBoAllocReply = call(
        &f.conn,
        method::BO_ALLOC,
        &NativeAdrenoAbiBoAlloc { bytes: pages * KERNEL_PAGE, align_log2: 12, contiguous: 0 },
    )
    .unwrap();
    // Upstream asks for an address of its own choosing (out of its books); the answer is the kernel's.
    let mapped: NativeAdrenoAbiBoMapReply = call(
        &f.conn,
        method::BO_MAP,
        &NativeAdrenoAbiBoMap { handle: made.handle, iova: 0x6000_0000, permissions: 3, writeback: 0, shareability: 2, reserved: 0 },
    )
    .unwrap();
    let cpu: NativeAdrenoAbiBoCpuMapReply =
        call(&f.conn, method::BO_CPU_MAP, &NativeAdrenoAbiBoCpuMap { handle: made.handle }).unwrap();
    assert_eq!(cpu.token as u64, made.handle, "a buffer's client memory is of the type that is its handle");
    assert_eq!(cpu.bytes, pages * KERNEL_PAGE);
    let (ptr, len) = transport::map_cpu_view_raw(f.connect, cpu.token).unwrap();
    Owned { handle: made.handle as u32, iova: mapped.iova, ptr, len }
}

impl Owned {
    /// Let go as upstream lets one go: the mapping, then the two calls.
    fn release(self, f: &Fixture) {
        transport::unmap_cpu_view_raw(f.connect, self.handle, self.ptr).unwrap();
        send(&f.conn, method::BO_CPU_UNMAP, &NativeAdrenoAbiBoCpuUnmap { handle: u64::from(self.handle), token: self.handle, reserved: 0 })
            .unwrap();
        send(&f.conn, method::BO_FREE, &NativeAdrenoAbiBoFree { handle: u64::from(self.handle) }).unwrap();
    }

    /// An IB at `offset` of this buffer, `words` long, as upstream names one.
    fn ib(&self, offset: u64, words: u64) -> NativeAdrenoAbiSubmitBuffer {
        NativeAdrenoAbiSubmitBuffer { handle: u64::from(self.handle), iova: self.iova + offset, bytes: words * 4 }
    }
}

/// A page of the caller's, aligned as the kernel asks.
#[repr(align(4096))]
#[derive(Clone, Copy)]
#[allow(dead_code)] // it is the pages that matter, not what is in them
struct Page([u8; 4096]);

fn import(f: &Fixture, address: u64, bytes: u64) -> Result<NativeAdrenoAbiBoAllocReply, Error> {
    call(&f.conn, method::BO_IMPORT, &NativeAdrenoAbiBoImport { address, bytes })
}

fn ask_param(f: &Fixture, param: u32) -> u64 {
    let mut req = MsmParam { pipe: 0x10, param, value: 0, len: 0, pad: 0 };
    f.kernel.channel().call(MSM_GET_PARAM, request_bytes_mut(&mut req)).unwrap();
    req.value
}

fn status_of(result: Result<impl Sized, Error>) -> Option<Status> {
    result.err().unwrap().status()
}

#[test]
fn the_kernel_is_asked_what_it_is_and_query_and_device_info_say_it() {
    let f = connected(1);
    let params: NativeAdrenoAbiParams = ask(&f.conn, method::QUERY).unwrap();
    assert_eq!(params.abi_version, wire::NATIVE_ADRENO_ABI_VERSION);
    assert_eq!(params.flags, params_flags::HOST_IMPORT, "host imports only: nothing is coherent, no status page, no manifest");
    assert_eq!(params.max_bo_bytes, GPU_BUFFER_MAX, "Metal's maxBufferLength is the kernel's largest buffer");
    let info: NativeAdrenoAbiDeviceInfo = ask(&f.conn, method::GET_DEVICE_INFO).unwrap();
    assert_eq!(info.chip_id, 0x4303_0b00, "the Alldocube U880's Adreno 732, as the kernel answers MSM_PARAM_CHIP_ID");
    assert_eq!(info.gmem_bytes, 0x0018_0000);
    assert_eq!(info.gmem_base, 0);
    assert_eq!(info.uche_trap_base, 0x0001_ffff_ffff_f000);
    assert_eq!(info.highest_bank_bit, 16);
    assert_eq!(info.ubwc_swizzle, 6);
    assert_eq!(info.macrotile_mode, 1);
    assert_eq!(info.ubwc_version, 4);
    // The window is upstream's books, and holds the kernel's addresses.
    assert!(info.va_start <= 0x5000_0000 && info.va_start + info.va_size > 0x1_0000_0000);
    // Asked of the kernel at open: the chip, GMEM, GMEM's base, UCHE, the three UBWC numbers, the recoveries.
    assert_eq!(f.kernel.calls(MSM_GET_PARAM), 8);
    assert_eq!(ask_param(&f, MSM_PARAM_FAULTS), 0, "Turnip's fault count is not ours");
    assert_eq!(ask_param(&f, HAKIOS_PARAM_GPU_RECOVERIES), 0);
    assert_eq!(f.kernel.calls(MSM_PARAM_VA_START), 0, "the kernel's window is not asked for (gpu_va=0: it would refuse)");
}

#[test]
fn a_service_that_is_not_the_gpu_is_refused_at_open() {
    // A kernel that does not answer what adreno7 answers is not used, whoever's port handed it to us.
    let kernel = FakeKernel::new();
    kernel.fail_next(MSM_GET_PARAM, K_IORETURN_UNSUPPORTED);
    assert_eq!(kernel.attach(FIRST_CONNECT + 200).err().unwrap().status(), Some(K_IORETURN_UNSUPPORTED));
    assert!(registry::get(FIRST_CONNECT + 200).is_none(), "nothing is kept of a connection that failed");
}

#[test]
fn an_owned_buffer_is_made_mapped_and_freed_as_the_kernels_buffers_are() {
    let f = connected(2);
    let bo = owned(&f, 3);
    assert_eq!(bo.len, 3 * 4096);
    assert_eq!(bo.iova, 0x5000_0000, "the first address the kernel gives");
    assert_eq!(f.kernel.buffer(bo.handle), Some((0x5000_0000, 3 * 4096, BufferKind::Owned)));
    // The mapping is the buffer's memory.
    unsafe { bo.ptr.write(0x5a) };
    let second = owned(&f, 1);
    assert_eq!(second.iova, 0x5000_0000 + 3 * 4096, "the next address is after it: the kernel's first fit");
    assert_eq!(f.kernel.calls(MSM_GEM_INFO), 2, "the address is asked of the kernel once per buffer, at BO_MAP");
    // Asked again: the same address, and of the kernel not at all.
    let again: NativeAdrenoAbiBoMapReply = call(
        &f.conn,
        method::BO_MAP,
        &NativeAdrenoAbiBoMap { handle: u64::from(bo.handle), iova: 0, permissions: 1, writeback: 0, shareability: 2, reserved: 0 },
    )
    .unwrap();
    assert_eq!(again.iova, bo.iova);
    assert_eq!(f.kernel.calls(MSM_GEM_INFO), 2);
    bo.release(&f);
    assert_eq!(f.kernel.live_buffers(), 1);
    assert_eq!(
        send(&f.conn, method::BO_FREE, &NativeAdrenoAbiBoFree { handle: 1 }).err(),
        Some(Error::InvalidBoHandle),
        "a handle given back is not there any more, as in the kernel"
    );
    second.release(&f);
    assert_eq!(f.kernel.live_buffers(), 0);
}

#[test]
fn bo_alloc_takes_what_the_kernel_takes_and_no_more() {
    let f = connected(3);
    let ask_for = |bytes: u64, contiguous: u32| {
        call::<_, NativeAdrenoAbiBoAllocReply>(&f.conn, method::BO_ALLOC, &NativeAdrenoAbiBoAlloc { bytes, align_log2: 12, contiguous })
    };
    assert!(matches!(ask_for(4097, 0), Err(Error::InvalidArgument(_))));
    assert!(matches!(ask_for(0, 0), Err(Error::InvalidArgument(_))));
    assert!(matches!(ask_for(GPU_BUFFER_MAX + 4096, 0), Err(Error::InvalidArgument(_))));
    assert!(matches!(ask_for(4096, 1), Err(Error::InvalidArgument(_))), "the kernel makes no contiguous buffer");
    assert!(matches!(translate::call(&f.conn, method::BO_ALLOC, &[0u8; 7], &mut []), Err(Error::AbiMismatch(_))));
    assert_eq!(ask_for(GPU_BUFFER_MAX, 0).unwrap().handle, 1, "the kernel's largest buffer is had");
    assert_eq!(f.kernel.live_buffers(), 1);
}

#[test]
fn a_kernel_refusal_is_its_status_and_a_buffer_stays_ours_until_the_kernel_closes_it() {
    let f = connected(4);
    f.kernel.fail_next(MSM_GEM_NEW, K_IORETURN_NO_MEMORY);
    let made = call::<_, NativeAdrenoAbiBoAllocReply>(&f.conn, method::BO_ALLOC, &NativeAdrenoAbiBoAlloc { bytes: 4096, align_log2: 12, contiguous: 0 });
    assert_eq!(status_of(made), Some(K_IORETURN_NO_MEMORY));
    let bo = owned(&f, 1);
    // The kernel refuses to close while the run is ending: the buffer is still known, that the retry finds it.
    f.kernel.fail_next(DRM_GEM_CLOSE, K_IORETURN_NOT_READY);
    let freed = send(&f.conn, method::BO_FREE, &NativeAdrenoAbiBoFree { handle: u64::from(bo.handle) });
    assert_eq!(status_of(freed), Some(K_IORETURN_NOT_READY));
    assert_eq!(f.kernel.live_buffers(), 1);
    send(&f.conn, method::BO_FREE, &NativeAdrenoAbiBoFree { handle: u64::from(bo.handle) }).unwrap();
    assert_eq!(f.kernel.live_buffers(), 0);
}

#[test]
fn host_memory_is_imported_by_its_pages_and_an_iosurface_by_its_id() {
    let f = connected(5);
    let mut pages = Box::new([Page([0u8; 4096]); 2]);
    let base = pages.as_mut_ptr() as u64;
    // Not an IOSurface: the kernel takes the pages (Linux's userptr), as Turnip's host imports go.
    let imported = import(&f, base, 8192).unwrap();
    assert_eq!((f.kernel.calls(HAKIOS_USER_MEMORY), f.kernel.calls(HAKIOS_SURFACE)), (1, 0));
    assert_eq!(f.kernel.buffer(imported.handle as u32).map(|b| b.2), Some(BufferKind::User));
    let mapped: NativeAdrenoAbiBoMapReply = call(
        &f.conn,
        method::BO_MAP,
        &NativeAdrenoAbiBoMap { handle: imported.handle, iova: 0x9000_0000, permissions: 1, writeback: 0, shareability: 2, reserved: 0 },
    )
    .unwrap();
    assert!(mapped.iova >= 0x5000_0000);
    // A buffer of the caller's pages has no CPU mapping of its own in the ABI: its memory is the caller's.
    assert!(matches!(
        call::<_, NativeAdrenoAbiBoCpuMapReply>(&f.conn, method::BO_CPU_MAP, &NativeAdrenoAbiBoCpuMap { handle: imported.handle }),
        Err(Error::InvalidArgument(_))
    ));
    let probe = |permissions: u32, reserved: u32| {
        call::<_, NativeAdrenoAbiBoMapReply>(
            &f.conn,
            method::BO_MAP,
            &NativeAdrenoAbiBoMap { handle: imported.handle, iova: 0, permissions, writeback: 0, shareability: 2, reserved },
        )
    };
    assert_eq!(status_of(probe(3, 1)), Some(K_IORETURN_UNSUPPORTED), "the uncached probe (reserved = 1) is not offered: our pages are cached, pushed out by the kernel");
    assert_eq!(status_of(probe(3, 7)), Some(K_IORETURN_BAD_ARGUMENT));
    // What is not in whole pages is not taken.
    assert!(matches!(import(&f, base + 16, 4096), Err(Error::InvalidArgument(_))));
    assert!(matches!(import(&f, base, 0), Err(Error::InvalidArgument(_))));

    // An IOSurface: the frontend names it, and the kernel is given its ID.
    f.kernel.add_surface(77, 320, 240, 1280);
    registry::note_iosurface(base, 8192, 77);
    let surface = import(&f, base, 8192).unwrap();
    assert_eq!(f.kernel.calls(HAKIOS_SURFACE), 1);
    assert_eq!(f.kernel.buffer(surface.handle as u32).map(|b| b.2), Some(BufferKind::Surface(77)));
    // The kernel answers the same IOSurface with the same handle: the second import stands on the first, and the
    // handle is the kernel's until the last of them is given back.
    let again = import(&f, base, 8192).unwrap();
    assert_eq!(again.handle, surface.handle);
    assert_eq!(f.kernel.surface_handle(77), Some(surface.handle as u32));
    send(&f.conn, method::BO_FREE, &NativeAdrenoAbiBoFree { handle: again.handle }).unwrap();
    assert_eq!(f.kernel.surface_handle(77), Some(surface.handle as u32), "one import still stands on it");
    send(&f.conn, method::BO_FREE, &NativeAdrenoAbiBoFree { handle: surface.handle }).unwrap();
    assert_eq!(f.kernel.surface_handle(77), None);
    // ... and the note went with the last of them: nothing stands on it, and the surface may be let go any moment.
    assert!(registry::iosurface_at(base, 8192).is_none(), "a note lives as long as a buffer imported by it");

    // A surface nobody named is the caller's pages, as any other host memory (the kernel still has 77).
    f.kernel.add_surface(78, 64, 64, 256);
    let unnamed = import(&f, base, 8192).unwrap();
    assert_eq!(f.kernel.buffer(unnamed.handle as u32).map(|b| b.2), Some(BufferKind::User));
    // A note covers what it names: an import reaching past its end is not the surface's.
    f.kernel.add_surface(79, 64, 64, 256);
    registry::note_iosurface(base, 4096, 79);
    let past = import(&f, base, 8192).unwrap();
    assert_eq!(f.kernel.buffer(past.handle as u32).map(|b| b.2), Some(BufferKind::User));
    // A note at the same base replaces the one before it; one forgotten is gone.
    assert_eq!(registry::iosurface_at(base, 4096).map(|n| n.iosurface_id), Some(79));
    registry::forget_iosurface(79);
    assert!(registry::iosurface_at(base, 4096).is_none());
    registry::forget_iosurface(77);
}

#[test]
fn a_surface_note_is_used_from_its_base_alone_and_lives_as_long_as_a_buffer_imported_by_it() {
    let f = connected(15);
    let mut pages = Box::new([Page([0u8; 4096]); 4]);
    let base = pages.as_mut_ptr() as u64;
    // (what the kernel was asked: by a surface's ID, by the caller's pages)
    let kinds = || (f.kernel.calls(HAKIOS_SURFACE), f.kernel.calls(HAKIOS_USER_MEMORY));
    let kind = |reply: &NativeAdrenoAbiBoAllocReply| f.kernel.buffer(reply.handle as u32).map(|b| b.2);
    let give_back = |handle: u64| send(&f.conn, method::BO_FREE, &NativeAdrenoAbiBoFree { handle }).unwrap();

    // From its base alone. The surface is four pages; a page into its range is asked for as any host memory is: the
    // caller's own (in a run it was the window server's buffer, in the range a surface let go long before had covered).
    f.kernel.add_surface(81, 320, 240, 1280);
    registry::note_iosurface(base, 16384, 81);
    let inside = import(&f, base + 4096, 4096).unwrap();
    assert_eq!(kinds(), (0, 1), "the kernel is not asked for a surface at an address the note does not start at");
    assert_eq!(kind(&inside), Some(BufferKind::User));
    // Upstream's scanout link asks for the surface's first page alone: the note's, from its base.
    let link = import(&f, base, 4096).unwrap();
    assert_eq!(kind(&link), Some(BufferKind::Surface(81)));
    // The root: the same kernel buffer, as the kernel answers the same surface.
    let root = import(&f, base, 16384).unwrap();
    assert_eq!(root.handle, link.handle);
    assert_eq!(kinds(), (2, 1));
    // One of the two let go: the note stays, the other still stands on it.
    give_back(link.handle);
    assert_eq!(registry::iosurface_at(base, 4096).map(|n| n.iosurface_id), Some(81));
    assert_eq!(f.kernel.surface_handle(81), Some(root.handle as u32));
    // The last: the note goes with the buffer, and the address is the caller's pages from then on.
    give_back(root.handle);
    assert!(registry::iosurface_at(base, 4096).is_none());
    let after = import(&f, base, 16384).unwrap();
    assert_eq!(kind(&after), Some(BufferKind::User));
    assert_eq!(kinds(), (2, 2));
    assert_eq!(registry::stats_of(&f.conn).surface_notes_stale, 0);

    // A note the kernel has no surface for (the surface is gone, and something else is mapped there): the kernel's
    // word is taken for it, the note is forgotten and counted, and the memory is had by its pages.
    registry::note_iosurface(base, 8192, 82);
    let stale = import(&f, base, 8192).unwrap();
    assert_eq!(kind(&stale), Some(BufferKind::User));
    assert_eq!(kinds(), (3, 3));
    assert!(registry::iosurface_at(base, 8192).is_none());
    let stats = registry::stats_of(&f.conn);
    assert_eq!((stats.surface_imports, stats.user_imports, stats.surface_notes_stale), (2, 3, 1));
    let mut buf = [0u8; 1024];
    let n = transport::nm_v2_hakios_stats_line(buf.as_mut_ptr() as *mut core::ffi::c_char, buf.len() as u32);
    assert!(String::from_utf8_lossy(&buf[..n as usize]).contains("stale surface notes 1"));
    // And the dead surface is not asked for again.
    let once_more = import(&f, base, 8192).unwrap();
    assert_eq!(kind(&once_more), Some(BufferKind::User));
    assert_eq!(kinds(), (3, 4));

    // Any other refusal is the kernel's to pass on: upstream retries such an import itself, and the note is what
    // its retry goes by.
    f.kernel.add_surface(83, 64, 64, 256);
    registry::note_iosurface(base, 8192, 83);
    f.kernel.fail_next(HAKIOS_SURFACE, K_IORETURN_NO_MEMORY);
    assert_eq!(status_of(import(&f, base, 8192)), Some(K_IORETURN_NO_MEMORY));
    assert_eq!(kinds(), (4, 4), "nothing is taken by its pages behind a refusal that is not that one");
    assert_eq!(registry::iosurface_at(base, 8192).map(|n| n.iosurface_id), Some(83));
    let retried = import(&f, base, 8192).unwrap();
    assert_eq!(kind(&retried), Some(BufferKind::Surface(83)));

    // A newer note at the same base is not the older buffer's to forget.
    f.kernel.add_surface(84, 64, 64, 256);
    registry::note_iosurface(base + 3 * 4096, 4096, 83);
    let older = import(&f, base + 3 * 4096, 4096).unwrap();
    assert_eq!(kind(&older), Some(BufferKind::Surface(83)));
    registry::note_iosurface(base + 3 * 4096, 4096, 84);
    let newer = import(&f, base + 3 * 4096, 4096).unwrap();
    assert_ne!(newer.handle, older.handle, "another surface: another kernel buffer");
    assert_eq!(registry::iosurface_at(base + 3 * 4096, 4096).map(|n| n.iosurface_id), Some(84));
    give_back(older.handle);
    assert_eq!(registry::iosurface_at(base + 3 * 4096, 4096).map(|n| n.iosurface_id), Some(84), "the newer note stays");
    give_back(newer.handle);
    assert!(registry::iosurface_at(base + 3 * 4096, 4096).is_none());

    // A connection that goes takes its buffers with it (the kernel closes them itself): their notes too, with no
    // `BO_FREE` coming for them.
    assert_eq!(registry::iosurface_at(base, 8192).map(|n| n.iosurface_id), Some(83));
    assert_eq!(f.conn.kernel_bo(retried.handle as u32).and_then(|b| b.surface.map(|k| k.iosurface_id)), Some(83));
    registry::remove(f.connect).unwrap();
    assert!(registry::iosurface_at(base, 8192).is_none());
    assert!(registry::iosurface_at(base + 3 * 4096, 4096).is_none());
}

#[test]
fn a_connection_nobody_removes_takes_its_surface_notes_with_it() {
    let kernel = FakeKernel::new();
    let conn = Arc::new(Conn::new(kernel.channel()));
    let mut pages = Box::new([Page([0u8; 4096]); 2]);
    let base = pages.as_mut_ptr() as u64;
    kernel.add_surface(85, 64, 64, 256);
    registry::note_iosurface(base, 8192, 85);
    let mut bytes = wire::as_bytes_mut(&mut NativeAdrenoAbiBoAllocReply::default()).to_vec();
    translate::call(&conn, method::BO_IMPORT, wire::as_bytes(&NativeAdrenoAbiBoImport { address: base, bytes: 8192 }), &mut bytes).unwrap();
    assert!(kernel.surface_handle(85).is_some(), "imported by the surface's ID");
    assert_eq!(registry::iosurface_at(base, 8192).map(|n| n.iosurface_id), Some(85));
    // The last reference to the connection, and no `remove`: its table and the notes its buffers stood on go together.
    drop(conn);
    assert!(registry::iosurface_at(base, 8192).is_none());
}

#[test]
fn the_oldest_surface_note_makes_way() {
    let base = 0x1000_0000;
    for i in 1..=5000u32 {
        registry::note_iosurface(base + u64::from(i) * 0x10_000, 4096, i);
    }
    assert!(registry::iosurface_at(base + 0x10_000, 4096).is_none(), "the first notes are gone");
    assert_eq!(registry::iosurface_at(base + 5000 * 0x10_000, 4096).map(|n| n.iosurface_id), Some(5000));
    for i in 1..=5000u32 {
        registry::forget_iosurface(i);
    }
}

#[test]
fn a_submission_names_its_ibs_and_the_touched_imports_and_the_written_surfaces_are_marked_drawn() {
    let f = connected(6);
    let ib = owned(&f, 4);
    let mut buffers = [NativeAdrenoAbiSubmitBuffer::default(); 128];
    buffers[0] = ib.ib(0, 16);
    buffers[1] = ib.ib(4096, 12);
    let plain: NativeAdrenoAbiSubmitReply = call(
        &f.conn,
        method::SUBMIT,
        &NativeAdrenoAbiSubmit { buffer_count: 2, reserved: 0, queue: 0, wait_fence: 0, wait_timeout_ns: 5_000_000_000, buffers },
    )
    .unwrap();
    assert_eq!(plain.fence, 1);
    let taken = f.kernel.last_submit().unwrap();
    assert_eq!(taken.fence, 1);
    assert_eq!(taken.bos, vec![MsmGemSubmitBo { flags: MSM_SUBMIT_BO_READ, handle: ib.handle, presumed: 0 }], "one buffer, named once, read");
    assert_eq!(
        taken.cmds,
        vec![
            MsmGemSubmitCmd { type_: MSM_SUBMIT_CMD_BUF, submit_idx: 0, submit_offset: 0, size: 64, pad: 0, nr_relocs: 0, relocs: 0 },
            MsmGemSubmitCmd { type_: MSM_SUBMIT_CMD_BUF, submit_idx: 0, submit_offset: 4096, size: 48, pad: 0, nr_relocs: 0, relocs: 0 },
        ]
    );
    assert_eq!(f.kernel.drawn(91), None);

    // The scoped form: the IBs, then the caller's buffers the pass touched.
    let mut pages = Box::new([Page([0u8; 4096]); 2]);
    let base = pages.as_mut_ptr() as u64;
    f.kernel.add_surface(91, 320, 240, 1280);
    registry::note_iosurface(base, 8192, 91);
    let drawn_into = import(&f, base, 8192).unwrap();
    let mut scoped = NativeAdrenoAbiSubmitScoped {
        buffer_count: 1,
        reserved: NATIVE_ADRENO_SUBMIT_SCOPED_IMPORTS | 2,
        queue: 0,
        wait_fence: 0,
        wait_timeout_ns: 0,
        ..NativeAdrenoAbiSubmitScoped::default()
    };
    scoped.buffers[0] = ib.ib(8192, 4);
    scoped.buffers[1] = NativeAdrenoAbiSubmitBuffer { handle: drawn_into.handle, iova: 0, bytes: 3 };
    scoped.buffers[2] = NativeAdrenoAbiSubmitBuffer { handle: u64::from(ib.handle), iova: 0, bytes: 1 };
    let reply: NativeAdrenoAbiSubmitReply = call(&f.conn, method::SUBMIT, &scoped).unwrap();
    assert_eq!(reply.fence, 2);
    let taken = f.kernel.last_submit().unwrap();
    assert_eq!(taken.bos.len(), 2, "the IB's buffer once, with what the import entry added to its flags");
    assert_eq!(taken.bos[0], MsmGemSubmitBo { flags: MSM_SUBMIT_BO_READ, handle: ib.handle, presumed: 0 });
    assert_eq!(taken.bos[1], MsmGemSubmitBo { flags: MSM_SUBMIT_BO_READ | MSM_SUBMIT_BO_WRITE, handle: drawn_into.handle as u32, presumed: 0 });
    assert_eq!(taken.cmds[0].submit_offset, 8192);
    assert_eq!(f.kernel.drawn(91), Some(2), "written: marked drawn, that the display waits for the submission");
    let stats = registry::stats_of(&f.conn);
    assert_eq!((stats.submits, stats.scoped_submits, stats.scoped_refused), (2, 1, 0));
    drop(pages);
}

#[test]
fn a_submission_that_names_what_is_not_there_is_refused_and_nothing_is_given() {
    let f = connected(7);
    let ib = owned(&f, 1);
    let mut sub = NativeAdrenoAbiSubmit { buffer_count: 1, queue: 0, ..NativeAdrenoAbiSubmit::default() };
    let submit = |sub: &NativeAdrenoAbiSubmit| call::<_, NativeAdrenoAbiSubmitReply>(&f.conn, method::SUBMIT, sub);
    // Past the buffer.
    sub.buffers[0] = ib.ib(8188, 2);
    assert!(matches!(submit(&sub), Err(Error::InvalidArgument(_))));
    // Not whole words.
    sub.buffers[0] = NativeAdrenoAbiSubmitBuffer { handle: u64::from(ib.handle), iova: ib.iova, bytes: 6 };
    assert!(matches!(submit(&sub), Err(Error::InvalidArgument(_))));
    // Nothing.
    sub.buffers[0] = ib.ib(0, 0);
    assert!(matches!(submit(&sub), Err(Error::InvalidArgument(_))));
    // More words than an indirect buffer's size field holds.
    sub.buffers[0] = NativeAdrenoAbiSubmitBuffer { handle: u64::from(ib.handle), iova: ib.iova, bytes: (GPU_IB_WORDS_MOST + 1) * 4 };
    assert!(matches!(submit(&sub), Err(Error::InvalidArgument(_))));
    // A buffer there is not.
    sub.buffers[0] = NativeAdrenoAbiSubmitBuffer { handle: 4242, iova: 0, bytes: 4 };
    assert_eq!(submit(&sub).err(), Some(Error::InvalidBoHandle));
    // No IB at all.
    sub.buffer_count = 0;
    assert!(matches!(submit(&sub), Err(Error::InvalidArgument(_))));
    // An import entry that is not one.
    let mut scoped = NativeAdrenoAbiSubmitScoped { buffer_count: 1, reserved: NATIVE_ADRENO_SUBMIT_SCOPED_IMPORTS | 1, queue: 0, ..NativeAdrenoAbiSubmitScoped::default() };
    scoped.buffers[0] = ib.ib(0, 4);
    scoped.buffers[1] = NativeAdrenoAbiSubmitBuffer { handle: u64::from(ib.handle), iova: 1, bytes: 3 };
    assert!(matches!(call::<_, NativeAdrenoAbiSubmitReply>(&f.conn, method::SUBMIT, &scoped), Err(Error::InvalidArgument(_))));
    assert!(f.kernel.submits().is_empty(), "nothing reached the core");
    assert_eq!(f.kernel.last_fence(), 0);
    ib.release(&f);
}

#[test]
fn a_submit_the_kernel_refuses_keeps_the_kernels_answer() {
    let f = connected(8);
    let ib = owned(&f, 1);
    f.kernel.fail_next(MSM_GEM_SUBMIT, K_IORETURN_BAD_ARGUMENT);
    let mut sub = NativeAdrenoAbiSubmit { buffer_count: 1, queue: 0, ..NativeAdrenoAbiSubmit::default() };
    sub.buffers[0] = ib.ib(0, 4);
    let err = call::<_, NativeAdrenoAbiSubmitReply>(&f.conn, method::SUBMIT, &sub).err().unwrap();
    assert_eq!(err.status(), Some(K_IORETURN_BAD_ARGUMENT), "upstream reads this one, and keeps to plain submits");
    assert_eq!(registry::stats_of(&f.conn).submits_refused, 1);
    ib.release(&f);
}

#[test]
fn a_queue_is_the_kernels_and_the_methods_there_are_none_of_are_unsupported() {
    let f = connected(9);
    let queue: NativeAdrenoAbiQueueReply = call(&f.conn, method::CREATE_QUEUE, &NativeAdrenoAbiQueue { queue: 0 }).unwrap();
    assert_eq!(queue.queue, 1);
    send(&f.conn, method::CLOSE_QUEUE, &NativeAdrenoAbiQueue { queue: queue.queue }).unwrap();
    // One ring: a priority is taken and sets nothing.
    send(&f.conn, method::SET_PRIORITY, &NativeAdrenoAbiPriority { foreground: 1, background: 3 }).unwrap();
    for m in [method::SUBMIT_MANIFEST, method::SUBMIT_MANIFEST_FLEX] {
        assert_eq!(
            status_of(translate::call(&f.conn, m, &[0u8; 48], &mut [])),
            Some(K_IORETURN_UNSUPPORTED),
            "method {m}: not advertised, and answered as a kernel without it"
        );
    }
    for m in [method::GET_METADATA, method::NOTE, method::GET_SURFACE_GEN, wire::NATIVE_ADRENO_HANDOFF_BASE, 0xffff] {
        assert_eq!(translate::call(&f.conn, m, &[], &mut []).err(), Some(Error::UnsupportedMethod(m)));
    }
    let meta = NativeAdrenoAbiMetadata { handle: 1, bytes: 4, reserved: 0, text: [0; 64] };
    assert_eq!(translate::call(&f.conn, method::SET_METADATA, wire::as_bytes(&meta), &mut []).err(), Some(Error::UnsupportedMethod(method::SET_METADATA)));
    let ts: NativeAdrenoAbiTimestamp = ask(&f.conn, method::GET_TIMESTAMP).unwrap();
    assert!(ts.ticks > 1_000_000, "a count at the always-on counter's rate");
}

#[test]
fn status_is_the_kernels_faults_and_suspends() {
    let f = connected(10);
    let st: NativeAdrenoAbiStatus = ask(&f.conn, method::GET_STATUS).unwrap();
    assert_eq!((st.faults, st.suspends), (0, 0));
    assert!(matches!(transport::poll_status_tunnel_raw(0, 0), Err(Error::InvalidArgument(_))), "no connection 0");
    f.kernel.recover();
    let st: NativeAdrenoAbiStatus = ask(&f.conn, method::GET_STATUS).unwrap();
    assert_eq!(st.faults, 1);
    assert_eq!(ask_param(&f, HAKIOS_PARAM_GPU_RECOVERIES), 1);
    assert_eq!(ask_param(&f, MSM_PARAM_FAULTS), 0, "and still Turnip's");
    assert_eq!(transport::poll_status_tunnel_raw(f.connect, 0).unwrap().faults, 1);
}

fn submitted(f: &Fixture) -> (Owned, u64) {
    let ib = owned(f, 2);
    let mut sub = NativeAdrenoAbiSubmit { buffer_count: 1, queue: 0, ..NativeAdrenoAbiSubmit::default() };
    sub.buffers[0] = ib.ib(0, 4);
    let reply: NativeAdrenoAbiSubmitReply = call(&f.conn, method::SUBMIT, &sub).unwrap();
    (ib, reply.fence)
}

#[test]
fn a_wait_is_relative_and_done_by_the_kernels_fence() {
    let f = connected(11);
    let (connect, kernel) = (f.connect, f.kernel.clone());
    kernel.set_auto_complete(false);
    let (ib, fence) = submitted(&f);
    // A fence never issued is the kernel's refusal, passed on.
    assert_eq!(status_of(transport::wait_fence_tunnel_raw(connect, 0, fence + 7, 1_000_000_000)), Some(K_IORETURN_BAD_ARGUMENT));
    // A look and no wait: not done, a timeout.
    let began = Instant::now();
    assert!(transport::wait_fence_tunnel_raw(connect, 0, fence, 0).unwrap_err().is_timeout());
    assert!(began.elapsed() < Duration::from_millis(100));
    // Twenty milliseconds, no more: the kernel is asked for what is left, slice by slice.
    let began = Instant::now();
    assert!(transport::wait_fence_tunnel_raw(connect, 0, fence, 20_000_000).unwrap_err().is_timeout());
    assert!(began.elapsed() >= Duration::from_millis(18) && began.elapsed() < Duration::from_millis(400), "{:?}", began.elapsed());
    // Done while it waits: the wait ends with it.
    let other = kernel.clone();
    let worker = std::thread::spawn(move || {
        std::thread::sleep(Duration::from_millis(30));
        other.complete_to(1);
    });
    let began = Instant::now();
    transport::wait_fence_tunnel_raw(connect, 0, fence, 5_000_000_000).unwrap();
    worker.join().unwrap();
    assert!(began.elapsed() < Duration::from_secs(2), "{:?}", began.elapsed());
    // A fence beyond a u32 cannot be one of the kernel's: never done. Fence 0 is nothing: done.
    assert!(transport::wait_fence_tunnel_raw(connect, 0, u64::from(u32::MAX) + 2, 0).unwrap_err().is_timeout());
    transport::wait_fence_tunnel_raw(connect, 0, 0, 0).unwrap();
    // (the twenty milliseconds may be asked for in two slices: ours and the kernel's clocks differ by a little)
    assert!((4..=5).contains(&kernel.calls(MSM_WAIT_FENCE)), "{}: two of those asked nothing of the kernel", kernel.calls(MSM_WAIT_FENCE));
    ib.release(&f);
}

#[test]
fn a_gpu_that_stopped_ends_a_wait_at_its_time_and_a_recovery_is_seen_in_the_status() {
    let f = connected(12);
    let (connect, kernel) = (f.connect, f.kernel.clone());
    kernel.set_auto_complete(false);
    let (ib, fence) = submitted(&f);
    // Stopped, and not recovered: the kernel waits for nothing now (asked for 30 ms, it came back at once), and
    // the transport keeps the caller's time: a timeout at the end of it, not a fault the kernel did not report.
    kernel.set_reported(true);
    let began = Instant::now();
    assert!(transport::wait_fence_tunnel_raw(connect, 0, fence, 30_000_000).unwrap_err().is_timeout());
    assert!(began.elapsed() >= Duration::from_millis(25) && began.elapsed() < Duration::from_secs(2));
    assert_eq!(transport::poll_status_tunnel_raw(connect, 0).unwrap().faults, 0);
    // Recovered (boot-arg `gpu_recover=1`): the kernel gives the lost submissions up as done, so the wait ends,
    // and the recovery is in the status: what upstream reads as the fault it is.
    kernel.recover();
    let began = Instant::now();
    transport::wait_fence_tunnel_raw(connect, 0, fence, 60_000_000_000).unwrap();
    assert!(began.elapsed() < Duration::from_secs(2));
    assert_eq!(transport::poll_status_tunnel_raw(connect, 0).unwrap().faults, 1);
    let stats = registry::stats_of(&f.conn);
    assert_eq!((stats.waits, stats.waits_timed_out, stats.waits_faulted), (2, 1, 0));
    ib.release(&f);
}

#[test]
fn a_wait_the_kernel_will_not_sit_out_is_a_fault_once_a_recovery_was_counted() {
    let f = connected(14);
    let (connect, kernel) = (f.connect, f.kernel.clone());
    kernel.set_auto_complete(false);
    let (ib, fence) = submitted(&f);
    kernel.set_reported(true);
    kernel.count_recovery();
    // Asked for a minute: the kernel came back at once (it waits for nothing), and a recovery is on record.
    let began = Instant::now();
    let err = transport::wait_fence_tunnel_raw(connect, 0, fence, 60_000_000_000).unwrap_err();
    assert!(!err.is_timeout(), "{err:?}: a fault is not a timeout to Metal");
    assert!(began.elapsed() < Duration::from_secs(2));
    assert_eq!(registry::stats_of(&f.conn).waits_faulted, 1);
    ib.release(&f);
}

#[test]
fn the_stats_line_says_what_went_over() {
    let f = connected(13);
    let bo = owned(&f, 1);
    let mut buf = [0u8; 1024];
    let n = transport::nm_v2_hakios_stats_line(buf.as_mut_ptr() as *mut core::ffi::c_char, buf.len() as u32);
    let line = String::from_utf8_lossy(&buf[..n as usize]).into_owned();
    assert!(line.contains("buffers made 1"), "{line}");
    assert!(line.contains("waits 0"), "{line}");
    assert!(line.contains("live kernel buffers 1"), "{line}");
    assert_eq!(transport::nm_v2_hakios_stats_line(core::ptr::null_mut(), 0), 0);
    let mut small = [0u8; 8];
    let n = transport::nm_v2_hakios_stats_line(small.as_mut_ptr() as *mut core::ffi::c_char, small.len() as u32);
    assert_eq!(n, 7, "what fits, and the NUL");
    bo.release(&f);
    assert_eq!(f.kernel.live_buffers(), 0);
}
