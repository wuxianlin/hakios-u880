// SPDX-License-Identifier: MIT
//! One ABI method after another: what each becomes on our kernel.
//!
//! Three things are decided here, and each is a decision about what our kernel is:
//!
//! 1. **Addresses.** Upstream asks the kernel for an address in `BO_MAP` and uses whatever address the kernel answers
//!    (`mapped_iova: map_rep.iova` in its `lib.rs`); its own allocator only keeps the books. Our kernel has one page
//!    table for every client and gives the address when the buffer is made (`MSM_GEM_INFO`, as Turnip learns it), so
//!    `BO_MAP` answers that. The window `GET_DEVICE_INFO` names is upstream's bookkeeping, not the kernel's: it is
//!    made large that the books never run out before the kernel does.
//! 2. **Order.** The kernel has one ring and ends every submission with a wait for the pipeline, so a submission
//!    cannot begin before the one before it is done: the `wait_fence` of a submit record asks for nothing more.
//!    A wait (`WAIT_FENCE`) is relative in the ABI and absolute in the kernel's, and the kernel waits at most 5 s
//!    (`GPU_PATIENCE_MS`) and not at all for a GPU that stopped: so it is asked in slices, and a slice the kernel did
//!    not sit out is a GPU that stopped.
//! 3. **What a submission names.** Upstream's scoped submit lists the IBs and the buffers of the caller's memory a
//!    pass touches, read or written. Every one of them is named to the kernel (`nr_bos`), the written ones with
//!    `MSM_SUBMIT_BO_WRITE`: that is how the kernel knows an IOSurface is being drawn into, and marks it drawn for
//!    its display to wait on (BoardGPU.cpp `submit`, `MiniIOSurfaceDrawn`).

use core::mem::size_of;
use std::sync::Arc;
use std::time::{Duration, Instant};

use crate::abi::{
    self as wire, method, params_flags, AbiWirePod, NativeAdrenoAbiBoAlloc, NativeAdrenoAbiBoAllocReply,
    NativeAdrenoAbiBoCpuMap, NativeAdrenoAbiBoCpuMapReply, NativeAdrenoAbiBoCpuUnmap, NativeAdrenoAbiBoFree,
    NativeAdrenoAbiBoImport, NativeAdrenoAbiBoMap, NativeAdrenoAbiBoMapReply, NativeAdrenoAbiDeviceInfo,
    NativeAdrenoAbiParams,
    NativeAdrenoAbiPriority, NativeAdrenoAbiQueue, NativeAdrenoAbiQueueReply, NativeAdrenoAbiStatus,
    NativeAdrenoAbiSubmit, NativeAdrenoAbiSubmitBuffer, NativeAdrenoAbiSubmitReply, NativeAdrenoAbiSubmitScoped,
    NativeAdrenoAbiTimestamp, NativeAdrenoAbiWaitFence, NATIVE_ADRENO_ABI_MAX_BUFFERS,
    NATIVE_ADRENO_ABI_SCOPED_MAX_BUFFERS, NATIVE_ADRENO_ABI_VERSION, NATIVE_ADRENO_SUBMIT_SCOPED_IMPORTS,
    NATIVE_ADRENO_SUBMIT_SCOPED_IMPORT_MASK,
};
use crate::channel::KernelChannel;
use crate::protocol::*;
use crate::registry::{self, bump, Conn, KernelBo, TransportConfig};

/// Why an ABI call failed, in upstream's terms (`XnuAdrenoError` has a variant for each).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Error {
    /// The kernel's IOReturn for `method`.
    IoKit { method: u32, status: i32 },
    InvalidArgument(&'static str),
    AbiMismatch(&'static str),
    UnsupportedMethod(u32),
    InvalidBoHandle,
    UnsupportedChip(u32),
}

impl Error {
    #[inline]
    pub fn iokit(method: u32, status: i32) -> Self {
        Error::IoKit { method, status }
    }

    /// The status the kernel answered, when it answered one.
    #[inline]
    pub fn status(&self) -> Option<i32> {
        match *self {
            Error::IoKit { status, .. } => Some(status),
            _ => None,
        }
    }

    #[inline]
    pub fn is_timeout(&self) -> bool {
        matches!(self, Error::IoKit { status: K_IORETURN_TIMEOUT, .. })
    }
}

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match *self {
            Error::IoKit { method, status } => {
                write!(f, "the kernel answered {status:#x} to ABI method {method}")
            }
            Error::InvalidArgument(why) => write!(f, "invalid argument: {why}"),
            Error::AbiMismatch(why) => write!(f, "ABI mismatch: {why}"),
            Error::UnsupportedMethod(m) => write!(f, "ABI method {m} is not offered here"),
            Error::InvalidBoHandle => write!(f, "no such buffer"),
            Error::UnsupportedChip(chip) => write!(f, "chip {chip:#x} is not one this transport serves"),
        }
    }
}

/// The window `GET_DEVICE_INFO` names for upstream's own address books. Not the kernel's: its addresses are its to
/// give, in `0x50000000..0x100000000` (adreno7.c `GPU_ADDRESSES_START/SIZE`). Large enough that the books are never
/// what runs out, and where the kernel's addresses lie, that a check against the window finds them inside.
pub const BOOKKEEPING_VA_START: u64 = 0x5000_0000;
pub const BOOKKEEPING_VA_SIZE: u64 = 0x40_0000_0000;

/// `UCHE_TRAP_BASE` as adreno7.c has it (`UCHE_TRAP_ADDRESS`), if the kernel does not answer the parameter.
const UCHE_TRAP_BASE_DEFAULT: u64 = 0x0001_ffff_ffff_f000;

/// UBWC 4.0 on this SoC (adreno7.c `gpu_ubwc`): there is no msm parameter for the version.
const UBWC_VERSION: u32 = 4;

/// A kernel wait is at most `GPU_PATIENCE_MS` (5 s): a slice is left under it that the kernel's own clock and ours
/// may differ a little.
const WAIT_SLICE_NS: u64 = 4_000_000_000;

/// A slice that ended this much before it was due says the kernel is not waiting any more (a GPU that stopped
/// answering is not waited for: BoardGPU.cpp `gpuWait`, `gGPUReported`), or that its clock is not the one the deadline
/// was read in; then the rest is waited here, at this pace.
const WAIT_EARLY_NS: u64 = 50_000_000;
const WAIT_POLL_SLEEP_NS: u64 = 500_000;

/// `MSM_PIPE_3D0` (Linux msm_drm.h): the pipe every request of ours names; the kernel reads the parameter alone.
const MSM_PIPE_3D0: u32 = 0x10;

/// The count of the always-on counter the GPU writes timestamps with (adreno7.c: the crystal's 19.2 MHz), in
/// nanoseconds: `GET_TIMESTAMP` has no register to read from user space and answers this clock at that rate.
#[inline]
const fn always_on_ticks(ns: u64) -> u64 {
    (ns / 10_000) * 192 + (ns % 10_000) * 192 / 10_000
}

/// The kernel's count of the 3D core's recoveries in this run, 0 where the kernel has no such parameter.
fn recoveries(conn: &Conn) -> u64 {
    get_param_or(conn, HAKIOS_PARAM_GPU_RECOVERIES, 0)
}

/// The caller's CLOCK_MONOTONIC, in nanoseconds: the clock the kernel's waits go by (BoardGPU.cpp `callersClock`,
/// hakios.drm.c `now_ns`).
pub fn monotonic_ns() -> u64 {
    #[cfg(any(target_os = "ios", target_os = "macos"))]
    {
        // Darwin's `struct timespec` on LP64: `__darwin_time_t tv_sec`, `long tv_nsec`: two 64-bit words.
        const CLOCK_MONOTONIC: i32 = 6;
        unsafe extern "C" {
            fn clock_gettime(clk_id: i32, tp: *mut MsmTimespec) -> i32;
        }
        let mut ts = MsmTimespec::default();
        let rc = unsafe { clock_gettime(CLOCK_MONOTONIC, &mut ts) };
        if rc == 0 && ts.seconds >= 0 && ts.nanoseconds >= 0 {
            (ts.seconds as u64) * 1_000_000_000 + ts.nanoseconds as u64
        } else {
            0
        }
    }
    #[cfg(not(any(target_os = "ios", target_os = "macos")))]
    {
        // A build host: a model of the kernel reads no deadline.
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_nanos() as u64)
            .unwrap_or(0)
    }
}

/// `slice_ns` from now, in the kernel's timespec.
#[inline]
fn deadline_after(slice_ns: u64) -> MsmTimespec {
    let ns = monotonic_ns().saturating_add(slice_ns);
    MsmTimespec { seconds: (ns / 1_000_000_000) as i64, nanoseconds: (ns % 1_000_000_000) as i64 }
}

#[inline]
fn elapsed_ns(from: Instant) -> u64 {
    u64::try_from(from.elapsed().as_nanos()).unwrap_or(u64::MAX)
}

/// Reads a request whole, as upstream sent it (`as_bytes(&req)`): any other length is not the ABI.
fn read<T: AbiWirePod>(input: &[u8], what: &'static str) -> Result<T, Error> {
    if input.len() != size_of::<T>() {
        return Err(Error::AbiMismatch(what));
    }
    let mut value = core::mem::MaybeUninit::<T>::uninit();
    // SAFETY: `T` is a `repr(C)` struct of plain data and every bit pattern is a value (`AbiWirePod`: that is what
    // the trait asks of whoever implements it), and `input` has `size_of::<T>()` bytes.
    unsafe {
        core::ptr::copy_nonoverlapping(input.as_ptr(), value.as_mut_ptr().cast::<u8>(), size_of::<T>());
        Ok(value.assume_init())
    }
}

/// Writes an answer into the room upstream left for it; the bytes written.
fn put<T: AbiWirePod>(output: &mut [u8], value: &T) -> usize {
    let bytes = wire::as_bytes(value);
    let n = output.len().min(bytes.len());
    output[..n].copy_from_slice(&bytes[..n]);
    n
}

#[inline]
fn kernel_call(conn: &Conn, abi_method: u32, selector: u32, data: &mut [u8]) -> Result<(), Error> {
    conn.channel.call(selector, data).map_err(|status| Error::iokit(abi_method, status))
}

/// `MSM_GET_PARAM` of one parameter.
fn get_param(conn: &Conn, abi_method: u32, param: u32) -> Result<u64, Error> {
    let mut req = MsmParam { pipe: MSM_PIPE_3D0, param, value: 0, len: 0, pad: 0 };
    kernel_call(conn, abi_method, MSM_GET_PARAM, request_bytes_mut(&mut req))?;
    Ok(req.value)
}

fn get_param_or(conn: &Conn, param: u32, fallback: u64) -> u64 {
    get_param(conn, 0, param).unwrap_or(fallback)
}

/// The GPU address the kernel gave a buffer, learned once.
fn learn_iova(conn: &Conn, handle: u32, abi_method: u32) -> Result<u64, Error> {
    let mut req = MsmGemInfo { handle, info: MSM_INFO_GET_IOVA, value: 0, len: 0, pad: 0 };
    kernel_call(conn, abi_method, MSM_GEM_INFO, request_bytes_mut(&mut req))?;
    if req.value == 0 {
        return Err(Error::InvalidBoHandle);
    }
    let mut state = conn.lock_state();
    if let Some(bo) = state.bos.get_mut(&handle) {
        bo.iova = Some(req.value);
    }
    Ok(req.value)
}

/// Makes the connection's answers from what the kernel says of itself: the hook is checked by name and by what it
/// answers (a GPU service that is not ours is not used).
pub fn open_on_channel(channel: Arc<dyn KernelChannel>) -> Result<Arc<Conn>, Error> {
    let conn = Arc::new(Conn::new(channel));
    let m = method::QUERY;
    // The chip's ID is the GPU's (the speed bin sits above it in the word); the rest are the SoC's UBWC numbers.
    // All of these the driver answers (`adreno7_gpu_parameter`); one it does not is not our GPU.
    let chip_id = get_param(&conn, m, MSM_PARAM_CHIP_ID)? as u32;
    let gmem_bytes = get_param(&conn, m, MSM_PARAM_GMEM_SIZE)? as u32;
    let gmem_base = get_param_or(&conn, MSM_PARAM_GMEM_BASE, 0);
    let uche_trap_base = get_param_or(&conn, MSM_PARAM_UCHE_TRAP_BASE, UCHE_TRAP_BASE_DEFAULT);
    let highest_bank_bit = get_param(&conn, m, MSM_PARAM_HIGHEST_BANK_BIT)? as u32;
    let ubwc_swizzle = get_param(&conn, m, MSM_PARAM_UBWC_SWIZZLE)? as u32;
    let macrotile_mode = get_param(&conn, m, MSM_PARAM_MACROTILE_MODE)? as u32;
    let faults_at_open = recoveries(&conn);
    let config = TransportConfig {
        params: NativeAdrenoAbiParams {
            abi_version: NATIVE_ADRENO_ABI_VERSION,
            input_bits: 48,
            output_bits: 40,
            // Host memory is had (`BO_IMPORT`). Nothing else is: the buffers are write-combined and the core's pages
            // are not cacheable, so no buffer is coherent (upstream keeps the processor's cache itself); there is no
            // status page, no manifest, and no scanout of compressed surfaces (its mode is bits 10-11: 0).
            flags: params_flags::HOST_IMPORT,
            max_bo_bytes: GPU_BUFFER_MAX,
        },
        device_info: NativeAdrenoAbiDeviceInfo {
            chip_id,
            gmem_bytes,
            gmem_base,
            uche_trap_base,
            va_start: BOOKKEEPING_VA_START,
            va_size: BOOKKEEPING_VA_SIZE,
            highest_bank_bit,
            ubwc_swizzle,
            macrotile_mode,
            ubwc_version: UBWC_VERSION,
            flags: 0,
            reserved: 0,
        },
        faults_at_open,
    };
    let _ = conn.config.set(config);
    Ok(conn)
}

/// One ABI method, as the trait's `call_tunnel` and the raw paths both come here.
pub fn call(conn: &Arc<Conn>, abi_method: u32, input: &[u8], output: &mut [u8]) -> Result<usize, Error> {
    bump(&conn.stats.calls);
    let result = dispatch(conn, abi_method, input, output);
    if result.is_err() {
        bump(&conn.stats.errors);
    }
    result
}

fn dispatch(conn: &Arc<Conn>, abi_method: u32, input: &[u8], output: &mut [u8]) -> Result<usize, Error> {
    match abi_method {
        method::QUERY => Ok(put(output, &conn.params())),
        method::GET_DEVICE_INFO => Ok(put(output, &conn.device_info())),
        method::BO_ALLOC => bo_alloc(conn, input, output),
        method::BO_IMPORT => bo_import(conn, input, output),
        method::BO_MAP => bo_map(conn, input, output),
        method::BO_FREE => bo_free(conn, input),
        method::BO_CPU_MAP => bo_cpu_map(conn, input, output),
        method::BO_CPU_UNMAP => {
            // The mapping was let go before this (`unmap_cpu_view`); a buffer's client memory is the kernel's
            // business alone, there is no token of ours to give back.
            read::<NativeAdrenoAbiBoCpuUnmap>(input, "bad BO_CPU_UNMAP size")?;
            Ok(0)
        }
        method::CREATE_QUEUE => create_queue(conn, input, output),
        method::CLOSE_QUEUE => close_queue(conn, input),
        method::SUBMIT => submit(conn, input, output),
        method::SUBMIT_MANIFEST | method::SUBMIT_MANIFEST_FLEX => {
            // Not advertised (`params_flags::SUBMIT_MANIFEST`): upstream sends these only if it is; answered as a
            // kernel that has no such method would, which is what makes it keep to `SUBMIT`.
            Err(Error::iokit(abi_method, K_IORETURN_UNSUPPORTED))
        }
        method::WAIT_FENCE => {
            let req = read::<NativeAdrenoAbiWaitFence>(input, "bad WAIT_FENCE size")?;
            wait_fence(conn, req.fence, req.timeout_ns).map(|()| 0)
        }
        method::GET_TIMESTAMP => Ok(put(output, &NativeAdrenoAbiTimestamp { ticks: always_on_ticks(monotonic_ns()) })),
        method::GET_STATUS => {
            // A recovery gives the lost submissions up as done (the waits on them end) and counts here: that is
            // what upstream's `GET_STATUS` tells its clients as a fault.
            let st = NativeAdrenoAbiStatus { faults: recoveries(conn), suspends: get_param_or(conn, MSM_PARAM_SUSPENDS, 0) };
            Ok(put(output, &st))
        }
        method::SET_PRIORITY => {
            read::<NativeAdrenoAbiPriority>(input, "bad SET_PRIORITY size")?;
            // One ring and no preemption (adreno7.c: "less what is for ... preemption"): nothing to set.
            Ok(0)
        }
        _ => Err(Error::UnsupportedMethod(abi_method)),
    }
}

fn bo_alloc(conn: &Conn, input: &[u8], output: &mut [u8]) -> Result<usize, Error> {
    let req = read::<NativeAdrenoAbiBoAlloc>(input, "bad BO_ALLOC size")?;
    if req.bytes == 0 || req.bytes % KERNEL_PAGE != 0 {
        return Err(Error::InvalidArgument("BO_ALLOC bytes not 4KiB multiple"));
    }
    if req.bytes > GPU_BUFFER_MAX {
        return Err(Error::InvalidArgument("BO_ALLOC larger than the kernel's largest buffer"));
    }
    if req.contiguous != 0 {
        return Err(Error::InvalidArgument("contiguous BO_ALLOC"));
    }
    // `align_log2`: the kernel's addresses are pages (4 KiB), as the table's are; more is not had and not needed.
    let mut new = MsmGemNew { size: req.bytes, flags: 0, handle: 0 };
    kernel_call(conn, method::BO_ALLOC, MSM_GEM_NEW, request_bytes_mut(&mut new))?;
    if new.handle == 0 {
        return Err(Error::iokit(method::BO_ALLOC, K_IORETURN_NO_MEMORY));
    }
    bump(&conn.stats.owned_allocs);
    let inserted = conn
        .lock_state()
        .bos
        .insert(new.handle, KernelBo { iova: None, bytes: req.bytes, imported: false, surface: None, refs: 1 })
        .is_none();
    if !inserted {
        // The kernel gave a handle this connection still has: it cannot be (a handle is reused after its close), and
        // it must not silently stand for two buffers. The kernel's new one is given back, and nothing kept of it.
        let mut close = DrmGemClose { handle: new.handle, pad: 0 };
        let _ = kernel_call(conn, method::BO_FREE, DRM_GEM_CLOSE, request_bytes_mut(&mut close));
        return Err(Error::AbiMismatch("the kernel gave a handle that is not free"));
    }
    Ok(put(output, &NativeAdrenoAbiBoAllocReply { handle: u64::from(new.handle) }))
}

fn bo_import(conn: &Conn, input: &[u8], output: &mut [u8]) -> Result<usize, Error> {
    let req = read::<NativeAdrenoAbiBoImport>(input, "bad BO_IMPORT size")?;
    if req.address == 0 || req.bytes == 0 {
        return Err(Error::InvalidArgument("BO_IMPORT of nothing"));
    }
    if req.address % KERNEL_PAGE != 0 || req.bytes % KERNEL_PAGE != 0 {
        return Err(Error::InvalidArgument("BO_IMPORT unaligned"));
    }
    if req.bytes > GPU_BUFFER_MAX {
        return Err(Error::InvalidArgument("BO_IMPORT larger than the kernel's largest buffer"));
    }
    // An IOSurface the frontend named at exactly this address: by its ID, that the kernel knows what it draws into and
    // what shows it. Anything else is the caller's own pages (a buffer made over memory of the program's:
    // `newBufferWithBytesNoCopy:`), whoever lives at the address now.
    let mut noted = registry::iosurface_at(req.address, req.bytes).map(|note| {
        (note.key(req.address), HakiosSurface {
            surface: note.iosurface_id,
            handle: 0,
            size: 0,
            offset: 0,
            row_bytes: 0,
            width: 0,
            height: 0,
            pixel_format: 0,
            planes: 0,
        })
    });
    let by_surface = match noted.as_mut() {
        Some((key, ask)) => match kernel_call(conn, method::BO_IMPORT, HAKIOS_SURFACE, request_bytes_mut(ask)) {
            Ok(()) => {
                bump(&conn.stats.surface_imports);
                Some((ask.handle, Some(*key)))
            }
            // The kernel has no such surface (BoardGPU.cpp `surfaceBuffer`: `MiniIOSurfaceCopy` found nothing): the
            // note is stale, whatever made it so. It is forgotten, and the memory is taken by its pages.
            Err(Error::IoKit { status: K_IORETURN_NOT_FOUND, .. }) => {
                registry::forget_surface(*key);
                bump(&conn.stats.surface_notes_stale);
                None
            }
            Err(e) => return Err(e),
        },
        None => None,
    };
    let (handle, surface) = match by_surface {
        Some(found) => found,
        None => {
            let mut user = HakiosUserMemory { address: req.address, size: req.bytes, handle: 0, flags: 0 };
            kernel_call(conn, method::BO_IMPORT, HAKIOS_USER_MEMORY, request_bytes_mut(&mut user))?;
            bump(&conn.stats.user_imports);
            (user.handle, None)
        }
    };
    if handle == 0 {
        return Err(Error::iokit(method::BO_IMPORT, K_IORETURN_NO_MEMORY));
    }
    // A note the kernel's buffer does not stand on (it answered a buffer that was made by another): nobody will
    // forget that one with a `BO_FREE`, so it goes now.
    let mut stray = None;
    let mut state = conn.lock_state();
    match state.bos.get_mut(&handle) {
        // The same IOSurface again: the kernel answers the handle it already gave (BoardGPU.cpp `surfaceBuffer`).
        Some(bo) if bo.imported => {
            if bo.surface != surface {
                stray = surface;
            }
            bo.refs = bo.refs.saturating_add(1);
        }
        Some(_) => return Err(Error::AbiMismatch("the kernel answered an import with a buffer of its own")),
        None => {
            state.bos.insert(handle, KernelBo { iova: None, bytes: req.bytes, imported: true, surface, refs: 1 });
        }
    }
    drop(state);
    if let Some(key) = stray {
        registry::forget_surface(key);
    }
    Ok(put(output, &NativeAdrenoAbiBoAllocReply { handle: u64::from(handle) }))
}

fn bo_map(conn: &Conn, input: &[u8], output: &mut [u8]) -> Result<usize, Error> {
    let req = read::<NativeAdrenoAbiBoMap>(input, "bad BO_MAP size")?;
    // The request carries two things of the kernel it was written for that ours has no notion of: how the buffer is
    // cached for the core (`writeback`, `shareability`: the boot arguments `gpu_cached`, `gpu_coherent` say, for
    // every buffer), and `reserved`, which asks for an import mapped uncached only if every page is. Ours are
    // ordinary cached pages the kernel pushes out at each submission, so that probe is answered "unsupported", as
    // upstream expects of a kernel without it, and it keeps to its own cache maintenance.
    if req.reserved == wire::map_flag::REQUIRE_UNCACHED {
        return Err(Error::iokit(method::BO_MAP, K_IORETURN_UNSUPPORTED));
    }
    if req.reserved != 0 {
        return Err(Error::iokit(method::BO_MAP, K_IORETURN_BAD_ARGUMENT));
    }
    let handle = u32::try_from(req.handle).map_err(|_| Error::InvalidBoHandle)?;
    let known = {
        let state = conn.lock_state();
        match state.bos.get(&handle) {
            None => return Err(Error::InvalidBoHandle),
            Some(bo) => bo.iova,
        }
    };
    let iova = match known {
        Some(iova) => iova,
        None => learn_iova(conn, handle, method::BO_MAP)?,
    };
    Ok(put(output, &NativeAdrenoAbiBoMapReply { iova }))
}

fn bo_free(conn: &Conn, input: &[u8]) -> Result<usize, Error> {
    let req = read::<NativeAdrenoAbiBoFree>(input, "bad BO_FREE size")?;
    let handle = u32::try_from(req.handle).map_err(|_| Error::InvalidBoHandle)?;
    let (bo, last) = {
        let mut state = conn.lock_state();
        let Some(bo) = state.bos.get_mut(&handle) else {
            return Err(Error::InvalidBoHandle);
        };
        bo.refs = bo.refs.saturating_sub(1);
        (*bo, bo.refs == 0)
    };
    if !last {
        return Ok(0);
    }
    conn.lock_state().bos.remove(&handle);
    let mut close = DrmGemClose { handle, pad: 0 };
    if let Err(e) = kernel_call(conn, method::BO_FREE, DRM_GEM_CLOSE, request_bytes_mut(&mut close)) {
        // Not closed (the kernel refuses while the run is ending, `kIOReturnNotReady`): the buffer is still the
        // kernel's and this connection's, that upstream's later attempt (`pending_bo_free_retries`) finds it.
        conn.lock_state().bos.insert(handle, KernelBo { refs: 1, ..bo });
        return Err(e);
    }
    // Closed: no buffer stands on the IOSurface's note any more, and the note goes with it. (The surface itself is
    // the frontend's to hold or let go: a note comes again with the next import, as every import of one is preceded.)
    if let Some(key) = bo.surface {
        registry::forget_surface(key);
    }
    Ok(0)
}

fn bo_cpu_map(conn: &Conn, input: &[u8], output: &mut [u8]) -> Result<usize, Error> {
    let req = read::<NativeAdrenoAbiBoCpuMap>(input, "bad BO_CPU_MAP size")?;
    let handle = u32::try_from(req.handle).map_err(|_| Error::InvalidBoHandle)?;
    let bo = conn.lock_state().bos.get(&handle).copied().ok_or(Error::InvalidBoHandle)?;
    if bo.imported {
        return Err(Error::InvalidArgument("imported BO has no CPU map token"));
    }
    // A buffer's client memory is of the type that is its handle (BoardGPU.cpp `clientMemoryForType`).
    Ok(put(output, &NativeAdrenoAbiBoCpuMapReply { token: handle, reserved: 0, bytes: bo.bytes }))
}

fn create_queue(conn: &Conn, input: &[u8], output: &mut [u8]) -> Result<usize, Error> {
    let _ = read::<NativeAdrenoAbiQueue>(input, "bad CREATE_QUEUE size")?;
    let mut queue = MsmSubmitqueue { flags: 0, prio: 0, id: 0 };
    kernel_call(conn, method::CREATE_QUEUE, MSM_SUBMITQUEUE_NEW, request_bytes_mut(&mut queue))?;
    conn.lock_state().queue = queue.id;
    Ok(put(output, &NativeAdrenoAbiQueueReply { queue: u64::from(queue.id) }))
}

fn close_queue(conn: &Conn, input: &[u8]) -> Result<usize, Error> {
    let req = read::<NativeAdrenoAbiQueue>(input, "bad CLOSE_QUEUE size")?;
    let mut queue = MsmSubmitqueue { flags: 0, prio: 0, id: u32::try_from(req.queue).unwrap_or(0) };
    kernel_call(conn, method::CLOSE_QUEUE, MSM_SUBMITQUEUE_CLOSE, request_bytes_mut(&mut queue))?;
    Ok(0)
}

/// A submit record's head, the same bytes in the plain and the scoped form; then `buffer_count` IBs, and in the
/// scoped form `import_count` entries more, each naming a buffer of the caller's memory the pass touched.
struct SubmitHead {
    queue: u64,
    buffer_count: usize,
    import_count: usize,
}

fn submit(conn: &Arc<Conn>, input: &[u8], output: &mut [u8]) -> Result<usize, Error> {
    // The record is read whole (a copy: `input` may not be aligned for the ABI's types), and kept while its
    // buffers are walked.
    enum Record {
        Plain(NativeAdrenoAbiSubmit),
        Scoped(NativeAdrenoAbiSubmitScoped),
    }
    let record = if input.len() == size_of::<NativeAdrenoAbiSubmit>() {
        Record::Plain(read::<NativeAdrenoAbiSubmit>(input, "bad SUBMIT size")?)
    } else if input.len() == size_of::<NativeAdrenoAbiSubmitScoped>() {
        Record::Scoped(read::<NativeAdrenoAbiSubmitScoped>(input, "bad SUBMIT size")?)
    } else {
        return Err(Error::AbiMismatch("bad SUBMIT size"));
    };
    let (head, buffers): (SubmitHead, &[NativeAdrenoAbiSubmitBuffer]) = match &record {
        Record::Plain(req) => {
            (SubmitHead { queue: req.queue, buffer_count: req.buffer_count as usize, import_count: 0 }, &req.buffers[..])
        }
        Record::Scoped(req) => {
            let scoped = (req.reserved & NATIVE_ADRENO_SUBMIT_SCOPED_IMPORTS) != 0;
            let import_count = if scoped { (req.reserved & NATIVE_ADRENO_SUBMIT_SCOPED_IMPORT_MASK) as usize } else { 0 };
            (SubmitHead { queue: req.queue, buffer_count: req.buffer_count as usize, import_count }, &req.buffers[..])
        }
    };
    let scoped = head.import_count != 0;
    let n_ib = head.buffer_count;
    if n_ib == 0 || n_ib > NATIVE_ADRENO_ABI_MAX_BUFFERS {
        return Err(Error::InvalidArgument("SUBMIT buffer_count out of range"));
    }
    if n_ib + head.import_count > NATIVE_ADRENO_ABI_SCOPED_MAX_BUFFERS {
        return Err(Error::InvalidArgument("scoped SUBMIT counts out of range"));
    }
    let entries = &buffers[..n_ib + head.import_count];

    // What the kernel is to be told, under the table's lock (short: no kernel call in it).
    let mut bos: Vec<MsmGemSubmitBo> = Vec::with_capacity(entries.len());
    let mut cmds: Vec<MsmGemSubmitCmd> = Vec::with_capacity(n_ib);
    let mut unknown_addresses: Vec<u32> = Vec::new();
    let mut import_misuse: Option<Error> = None;
    {
        let state = conn.lock_state();
        let index_of = |bos: &mut Vec<MsmGemSubmitBo>, handle: u32, flags: u32| -> u32 {
            if let Some(i) = bos.iter().position(|b| b.handle == handle) {
                bos[i].flags |= flags;
                i as u32
            } else {
                bos.push(MsmGemSubmitBo { flags, handle, presumed: 0 });
                (bos.len() - 1) as u32
            }
        };
        for (i, sb) in entries.iter().enumerate() {
            let handle = u32::try_from(sb.handle).map_err(|_| Error::InvalidBoHandle)?;
            let Some(bo) = state.bos.get(&handle) else {
                return Err(Error::InvalidBoHandle);
            };
            if i < n_ib {
                // An IB: read by the command processor out of the buffer `handle` names, at `iova`, `bytes` long.
                let Some(offset) = bo.iova.map(|base| sb.iova.checked_sub(base)).flatten() else {
                    unknown_addresses.push(handle);
                    continue;
                };
                if sb.bytes == 0
                    || (sb.bytes & 3) != 0
                    || sb.bytes / 4 > GPU_IB_WORDS_MOST
                    || offset > bo.bytes
                    || sb.bytes > bo.bytes - offset
                {
                    return Err(Error::InvalidArgument("SUBMIT buffer out of BO range"));
                }
                let submit_idx = index_of(&mut bos, handle, MSM_SUBMIT_BO_READ);
                cmds.push(MsmGemSubmitCmd {
                    type_: MSM_SUBMIT_CMD_BUF,
                    submit_idx,
                    submit_offset: offset as u32,
                    size: sb.bytes as u32,
                    pad: 0,
                    nr_relocs: 0,
                    relocs: 0,
                });
            } else {
                // A touched import: `iova` is 0 and `bytes` says how it is touched, 1 read, 3 read and written.
                if sb.iova != 0 || (sb.bytes != 1 && sb.bytes != 3) {
                    import_misuse = Some(Error::InvalidArgument("invalid scoped import entry"));
                } else {
                    let flags = MSM_SUBMIT_BO_READ | if sb.bytes == 3 { MSM_SUBMIT_BO_WRITE } else { 0 };
                    index_of(&mut bos, handle, flags);
                }
            }
        }
    }
    if let Some(e) = import_misuse {
        return Err(e);
    }
    // An address not learned yet (a buffer never mapped by the ABI path): asked of the kernel now, no lock held.
    if !unknown_addresses.is_empty() {
        for handle in &unknown_addresses {
            learn_iova(conn, *handle, method::SUBMIT)?;
        }
        // Once more with the addresses known: the same walk, a table that is whole.
        return submit(conn, input, output);
    }
    if cmds.is_empty() {
        return Err(Error::InvalidArgument("a submission of nothing for the core"));
    }

    let queueid = conn.lock_state().queue;
    let mut req = MsmGemSubmit {
        flags: 0,
        fence: 0,
        nr_bos: bos.len() as u32,
        nr_cmds: cmds.len() as u32,
        bos: bos.as_ptr() as u64,
        cmds: cmds.as_ptr() as u64,
        fence_fd: -1,
        queueid,
        in_syncobjs: 0,
        out_syncobjs: 0,
        nr_in_syncobjs: 0,
        nr_out_syncobjs: 0,
        syncobj_stride: 0,
        pad: 0,
    };
    // `wait_fence` and `wait_timeout_ns` of the record are not passed on: on the one ring this submission is behind
    // the fence's already (see the module's note).
    let _ = head.queue;
    if let Err(status) = conn.channel.call(MSM_GEM_SUBMIT, request_bytes_mut(&mut req)) {
        bump(&conn.stats.submits_refused);
        return Err(Error::iokit(method::SUBMIT, status));
    }
    if req.fence == 0 {
        bump(&conn.stats.submits_refused);
        return Err(Error::iokit(method::SUBMIT, K_IORETURN_TIMEOUT));
    }
    bump(&conn.stats.submits);
    if scoped {
        bump(&conn.stats.scoped_submits);
    }
    Ok(put(output, &NativeAdrenoAbiSubmitReply { fence: u64::from(req.fence) }))
}

/// `WAIT_FENCE`: done, or a timeout (which Metal is told of as one), or a GPU that stopped (a fault). The kernel's
/// wait is absolute and at most 5 s long, so a longer one is slices of it; the time gone by is measured here, that
/// the answer does not stand on the kernel's clock and ours agreeing to the nanosecond.
pub fn wait_fence(conn: &Arc<Conn>, fence_value: u64, timeout_ns: u64) -> Result<(), Error> {
    bump(&conn.stats.waits);
    let Ok(fence) = u32::try_from(fence_value) else {
        bump(&conn.stats.waits_timed_out);
        return Err(Error::iokit(method::WAIT_FENCE, K_IORETURN_TIMEOUT));
    };
    if fence == 0 {
        return Ok(());
    }
    let began = Instant::now();
    let faults_at_open = conn.config().map(|c| c.faults_at_open).unwrap_or(0);
    loop {
        let gone = elapsed_ns(began);
        let remaining = timeout_ns.saturating_sub(gone);
        let slice = remaining.min(WAIT_SLICE_NS);
        let mut req = MsmWaitFence { fence, flags: 0, timeout: deadline_after(slice), queueid: 0 };
        let slice_began = Instant::now();
        let answered = conn.channel.call(MSM_WAIT_FENCE, request_bytes_mut(&mut req));
        match answered {
            Ok(()) => return Ok(()),
            Err(status) if status == K_IORETURN_TIMEOUT || status == K_IORETURN_BUSY => {}
            Err(status) => return Err(Error::iokit(method::WAIT_FENCE, status)),
        }
        let sat = elapsed_ns(slice_began);
        if remaining == 0 {
            bump(&conn.stats.waits_timed_out);
            return Err(Error::iokit(method::WAIT_FENCE, K_IORETURN_TIMEOUT));
        }
        if slice >= WAIT_EARLY_NS && sat + WAIT_EARLY_NS < slice {
            // The kernel came back long before it was due: it is not waiting for the core any more. If the core was
            // recovered (what the kernel counts in `MSM_PARAM_FAULTS`), what was given to it is lost, and no wait
            // would ever end: a fault then, now.
            if recoveries(conn) != faults_at_open {
                bump(&conn.stats.waits_faulted);
                return Err(Error::iokit(method::WAIT_FENCE, K_IORETURN_NOT_READY));
            }
        }
        // Otherwise: the rest, at the kernel's own pace of looking (`GPU_ASK_AGAIN_US` is 200 us there).
        std::thread::sleep(Duration::from_nanos(remaining.min(WAIT_POLL_SLEEP_NS)));
    }
}

/// `GET_STATUS` as the raw path takes it outside the device's lock.
pub fn poll_status(conn: &Arc<Conn>) -> Result<NativeAdrenoAbiStatus, Error> {
    let mut st = NativeAdrenoAbiStatus::default();
    call(conn, method::GET_STATUS, &[], wire::as_bytes_mut(&mut st))?;
    Ok(st)
}

/// A buffer's client memory, mapped (`IOConnectMapMemory64` in the kernel's channel).
pub fn map_cpu_view(conn: &Arc<Conn>, token: u32) -> Result<(*mut u8, usize), Error> {
    conn.channel.map_memory(token).map_err(|status| Error::iokit(method::BO_CPU_MAP, status))
}

pub fn unmap_cpu_view(conn: &Arc<Conn>, token: u32, address: *mut u8) -> Result<(), Error> {
    conn.channel.unmap_memory(token, address).map_err(|status| Error::iokit(method::BO_CPU_UNMAP, status))
}

/// A connection by its `connect`, for the raw paths; none after it closed.
pub fn conn(connect: u32) -> Result<Arc<Conn>, Error> {
    registry::get(connect).ok_or(Error::InvalidArgument("no such connection"))
}

/// Makes the connection of a channel -- what the kernel answers of itself, read once -- and names it `connect`
/// (the IOKit connection's name; a number of the test's choosing for a model). The caller closes the channel if
/// this fails.
pub fn attach(connect: u32, channel: Arc<dyn KernelChannel>) -> Result<Arc<Conn>, Error> {
    let conn = open_on_channel(channel)?;
    registry::insert(connect, conn.clone());
    Ok(conn)
}

/// Waits for a fence through a `connect`, as the raw path does (`wait_fence_tunnel_raw`).
pub fn wait_fence_raw(connect: u32, fence_value: u64, timeout_ns: u64) -> Result<(), Error> {
    wait_fence(&conn(connect)?, fence_value, timeout_ns)
}
