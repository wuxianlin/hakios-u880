// SPDX-License-Identifier: MIT
//! A model of the kernel's GPU user client for a build host: what `HakiosGPUUserClient` does, request by request,
//! as BoardGPU.cpp does it (the port's kernel, 2026-12-23), with none of the GPU.
//!
//! It is as strict as the kernel and no stricter about what a request may hold, and strict where the kernel would
//! be careless with a wrong one: every request must be exactly its structure's size, a request naming a buffer the
//! connection has not is refused. Submissions are recorded as the kernel takes them (`RecordedSubmit`), fences are
//! the kernel's one counter for every client, a surface written by a submission is marked drawn for its display, and
//! a GPU that stops answering is `reported`, as BoardGPU.cpp's `gGPUReported`.

use std::collections::BTreeMap;
use std::ffi::CStr;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;

use crate::iokit::{IokitCalls, MAIN_PORT_DEFAULT};

/// Reads `count` elements at `address` as the kernel's `copyin` would: the model's `MSM_GEM_SUBMIT` reads the two
/// arrays the request names. `None` if the address names nothing.
///
/// # Safety
/// `address` must name `count` elements of this process that stay mapped and unaltered for the call: the caller keeps
/// the arrays alive.
unsafe fn copy_in<T: Copy>(address: u64, count: usize) -> Option<Vec<T>> {
    if address == 0 || count == 0 || count > (isize::MAX as usize) / core::mem::size_of::<T>() {
        return None;
    }
    // SAFETY: the caller keeps `count` elements at `address` mapped and unaltered for this call.
    unsafe { Some(core::slice::from_raw_parts(address as *const T, count).to_vec()) }
}

use crate::abi::{AbiWirePod, NativeAdrenoAbiStatus};
use crate::channel::KernelChannel;
use crate::protocol::*;
use crate::registry::Conn;
use crate::translate;

/// What the kernel says of the GPU (adreno7.c): the Alldocube U880's Adreno 732.
pub const CHIP_ID: u64 = 0x4303_0b00;
pub const GMEM_SIZE: u64 = 0x0018_0000;
pub const HIGHEST_BANK_BIT: u64 = 16;
pub const UBWC_SWIZZLE: u64 = 6;
pub const MACROTILE_MODE: u64 = 1;
pub const UCHE_TRAP_BASE: u64 = 0x0001_ffff_ffff_f000;
/// `GPU_ADDRESSES_START/SIZE`: where the kernel gives the 3D core's addresses, and how many.
pub const ADDRESSES_START: u64 = 0x5000_0000;
pub const ADDRESSES_SIZE: u64 = 0xb000_0000;

/// The first `io_connect_t` a model is registered under; the next ones follow (`connect` after `connect`).
pub const FIRST_CONNECT: u32 = 0x7f00_0000;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum BufferKind {
    /// `MSM_GEM_NEW`: kernel memory.
    Owned,
    /// `HAKIOS_USER_MEMORY`: the caller's pages.
    User,
    /// `HAKIOS_SURFACE`: an IOSurface's memory, of that ID.
    Surface(u32),
}

/// A buffer as the kernel keeps one (`struct gpu_buffer`).
#[derive(Debug)]
pub struct FakeBuffer {
    pub address: u64,
    pub size: u64,
    pub kind: BufferKind,
    /// The memory itself where the kernel has it of its own; `None` for the caller's pages.
    pub backing: Option<Arc<Vec<u8>>>,
}

/// An IOSurface of the model: the size of the GPU buffer the kernel makes of it (`surfaceBuffer`: its pixels, with
/// the room freedreno's layout asks past the last row) and the memory.
#[derive(Debug)]
pub struct FakeSurface {
    pub buffer_bytes: u64,
    pub row_bytes: u32,
    pub width: u32,
    pub height: u32,
    backing: Arc<Vec<u8>>,
}

/// A submission as the kernel took it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RecordedSubmit {
    pub queueid: u32,
    pub bos: Vec<MsmGemSubmitBo>,
    pub cmds: Vec<MsmGemSubmitCmd>,
    pub fence: u32,
}

#[derive(Debug, Default)]
struct Inner {
    buffers: BTreeMap<u32, FakeBuffer>,
    /// Where the search for a free handle starts (`fNextBuffer`).
    next_buffer: u32,
    next_queue: u32,
    surfaces: BTreeMap<u32, FakeSurface>,
    fence: u32,
    done: u32,
    reported: bool,
    faults: u64,
    auto_complete: bool,
    /// The IOSurfaces a submission wrote, and the submission (`surface->drawn`).
    drawn: BTreeMap<u32, u32>,
    submits: Vec<RecordedSubmit>,
    fail_next: Option<(u32, i32)>,
    calls: BTreeMap<u32, u64>,
    /// The memory of the buffers that are mapped in the "process": alive until unmapped, as the kernel's is.
    mapped: Vec<(usize, Arc<Vec<u8>>)>,
    /// Whether `MSM_PARAM_VA_START/SIZE` are answered (the kernel does with `gpu_va=1`; not by default).
    answers_va: bool,
    /// Above the chip ID in `MSM_PARAM_CHIP_ID`, as the kernel puts it (`GPU_CHIP_ID | (uint64_t)speed_bin << 32`).
    speed_bin: u32,
}

/// The model.
#[derive(Debug)]
pub struct FakeKernel {
    inner: Mutex<Inner>,
}

/// The model's channel: the same calls as IOKit's, answered by the model.
pub struct FakeChannel(pub Arc<FakeKernel>);

impl std::fmt::Debug for FakeChannel {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("FakeChannel").finish_non_exhaustive()
    }
}

/// The port the model's `IOServiceGetMatchingService` answers for the GPU's service: a name of the model's own.
pub const SERVICE: u32 = 0x2a11;
/// What the model's `mach_task_self()` says.
pub const TASK_SELF: u32 = 0x1b03;

/// IOKit's calls as a model answers them, over the model of the kernel: the GPU is found by its name, through the
/// main port that is the default one (as the framework finds it: a port that is no port names no service), opened
/// once by `IOServiceOpen`, and every call of the connection then answered by the kernel's model, as the channel's is.
/// What the calls were is kept (`log`), that a test reads them.
#[derive(Debug)]
pub struct FakeIokit {
    kernel: Arc<FakeKernel>,
    log: Mutex<Vec<String>>,
    next_connect: AtomicU32,
    /// `IOServiceOpen`'s answer when it is a refusal (the kernel's `gpu_only`, a GPU not ready: BoardGPU.cpp
    /// `HakiosGPUUserClient::start`).
    refuse_open: Mutex<Option<i32>>,
    no_service: AtomicBool,
    channels: Mutex<BTreeMap<u32, Arc<FakeChannel>>>,
}

impl FakeIokit {
    pub fn new(kernel: Arc<FakeKernel>, first_connect: u32) -> Arc<Self> {
        Arc::new(Self {
            kernel,
            log: Mutex::new(Vec::new()),
            next_connect: AtomicU32::new(first_connect),
            refuse_open: Mutex::new(None),
            no_service: AtomicBool::new(false),
            channels: Mutex::new(BTreeMap::new()),
        })
    }

    /// The next `IOServiceOpen` is answered `status` (a refusal).
    pub fn refuse_open(&self, status: i32) {
        *self.refuse_open.lock().unwrap_or_else(|p| p.into_inner()) = Some(status);
    }

    /// No service is found, whatever is asked for.
    pub fn no_service(&self) {
        self.no_service.store(true, Ordering::Relaxed);
    }

    /// The calls so far, each on a line of its own.
    pub fn log(&self) -> Vec<String> {
        self.log.lock().unwrap_or_else(|p| p.into_inner()).clone()
    }

    /// Forgets the calls so far (a test reads what comes after an open).
    pub fn clear_log(&self) {
        self.log.lock().unwrap_or_else(|p| p.into_inner()).clear();
    }

    fn say(&self, line: String) {
        self.log.lock().unwrap_or_else(|p| p.into_inner()).push(line);
    }

    fn channel_of(&self, connect: u32) -> Option<Arc<FakeChannel>> {
        self.channels.lock().unwrap_or_else(|p| p.into_inner()).get(&connect).cloned()
    }
}

impl IokitCalls for FakeIokit {
    fn task_self(&self) -> u32 {
        TASK_SELF
    }

    fn matching_service(&self, main_port: u32, name: &CStr) -> u32 {
        let found = main_port == MAIN_PORT_DEFAULT && !self.no_service.load(Ordering::Relaxed) && name.to_bytes() == crate::protocol::GPU_SERVICE_NAME.as_bytes();
        self.say(format!("IOServiceGetMatchingService(main port {main_port:#x}, {name:?}) -> {}", if found { "a service" } else { "no service" }));
        if found {
            SERVICE
        } else {
            0
        }
    }

    fn service_open(&self, service: u32, owning_task: u32, open_type: u32, connect: &mut u32) -> i32 {
        if let Some(status) = *self.refuse_open.lock().unwrap_or_else(|p| p.into_inner()) {
            self.say(format!("IOServiceOpen(service {service:#x}, task {owning_task:#x}, type {open_type}) -> refused {status:#x}"));
            return status;
        }
        *connect = self.next_connect.fetch_add(1, Ordering::Relaxed);
        self.channels.lock().unwrap_or_else(|p| p.into_inner()).insert(*connect, Arc::new(FakeChannel(self.kernel.clone())));
        self.say(format!("IOServiceOpen(service {service:#x}, task {owning_task:#x}, type {open_type}) -> connect {connect:#x}"));
        0
    }

    fn service_close(&self, connect: u32) -> i32 {
        self.say(format!("IOServiceClose({connect:#x})"));
        0
    }

    fn object_release(&self, object: u32) -> i32 {
        self.say(format!("IOObjectRelease({object:#x})"));
        0
    }

    fn call_struct_method(&self, connect: u32, selector: u32, data: &mut [u8]) -> i32 {
        match self.channel_of(connect) {
            Some(channel) => channel.call(selector, data).err().unwrap_or(0),
            None => K_IORETURN_NOT_OPEN,
        }
    }

    fn connect_map_memory_64(
        &self,
        connect: u32,
        memory_type: u32,
        into_task: u32,
        options: u32,
        at_address: &mut u64,
        of_size: &mut u64,
    ) -> i32 {
        let _ = (into_task, options);
        self.say(format!("IOConnectMapMemory64({connect:#x}, handle {memory_type})"));
        match self.channel_of(connect).map(|c| c.map_memory(memory_type)) {
            Some(Ok((address, bytes))) => {
                *at_address = address as u64;
                *of_size = bytes as u64;
                0
            }
            Some(Err(status)) => status,
            None => K_IORETURN_NOT_OPEN,
        }
    }

    fn connect_unmap_memory_64(&self, connect: u32, memory_type: u32, from_task: u32, at_address: u64) -> i32 {
        let _ = from_task;
        self.say(format!("IOConnectUnmapMemory64({connect:#x}, handle {memory_type})"));
        match self.channel_of(connect) {
            Some(channel) => channel.unmap_memory(memory_type, at_address as *mut u8).err().unwrap_or(0),
            None => K_IORETURN_NOT_OPEN,
        }
    }
}

fn round_page(bytes: u64) -> u64 {
    bytes.checked_add(KERNEL_PAGE - 1).map(|v| v / KERNEL_PAGE * KERNEL_PAGE).unwrap_or(0)
}

fn inner_of(kernel: &FakeKernel) -> std::sync::MutexGuard<'_, Inner> {
    kernel.inner.lock().unwrap_or_else(|p| p.into_inner())
}

impl FakeKernel {
    pub fn new() -> Arc<Self> {
        Arc::new(Self { inner: Mutex::new(Inner { auto_complete: true, ..Inner::default() }) })
    }

    pub fn channel(self: &Arc<Self>) -> Arc<dyn KernelChannel> {
        Arc::new(FakeChannel(self.clone()))
    }

    /// A connection to the model, as the transport makes one on the kernel (`translate::attach`).
    pub fn attach(self: &Arc<Self>, connect: u32) -> Result<Arc<Conn>, translate::Error> {
        translate::attach(connect, self.channel())
    }

    /// An IOSurface of `alloc_bytes` of pixels, `row_bytes` a row.
    pub fn add_surface(&self, id: u32, width: u32, height: u32, row_bytes: u32) {
        let alloc = round_page(u64::from(row_bytes) * u64::from(height));
        let buffer_bytes = round_page(alloc + 4 * u64::from(row_bytes)) + KERNEL_PAGE;
        inner_of(self).surfaces.insert(
            id,
            FakeSurface {
                buffer_bytes,
                row_bytes,
                width,
                height,
                backing: Arc::new(vec![0u8; alloc as usize]),
            },
        );
    }

    pub fn remove_surface(&self, id: u32) {
        inner_of(self).surfaces.remove(&id);
    }

    /// The core is done with everything to `fence`.
    pub fn complete_to(&self, fence: u32) {
        let mut inner = inner_of(self);
        if (fence as i32).wrapping_sub(inner.done as i32) > 0 {
            inner.done = fence;
        }
    }

    /// Whether every submission is done as soon as it is taken (the kernel: when the core has run it).
    pub fn set_auto_complete(&self, yes: bool) {
        inner_of(self).auto_complete = yes;
    }

    /// The next call of `selector` is answered `status`, and nothing is done (`fail_next`).
    pub fn fail_next(&self, selector: u32, status: i32) {
        inner_of(self).fail_next = Some((selector, status));
    }

    /// A GPU that stopped answering is not waited for any more (`gGPUReported`).
    pub fn set_reported(&self, yes: bool) {
        inner_of(self).reported = yes;
    }

    /// The kernel recovers the core (`adreno7_gpu_recover`, boot-arg `gpu_recover=1`): what it was given is lost,
    /// "submissions up to the last are given up as done" (the fence word is set to the last submission), the
    /// recoveries are counted (what `MSM_PARAM_FAULTS` says), and it waits again.
    pub fn recover(&self) {
        let mut inner = inner_of(self);
        inner.faults += 1;
        inner.done = inner.fence;
        inner.reported = false;
    }

    /// A recovery counted, and the fence left as it was: for the transport's own fault path, that a wait the kernel
    /// will not sit out ends as a fault when a recovery was counted.
    pub fn count_recovery(&self) {
        let mut inner = inner_of(self);
        inner.faults += 1;
    }

    /// `MSM_PARAM_VA_START/SIZE` answered (boot-arg `gpu_va`).
    pub fn set_answers_va(&self, yes: bool) {
        inner_of(self).answers_va = yes;
    }

    /// The speed bin the kernel reads and puts above the chip ID (`MSM_PARAM_CHIP_ID`).
    pub fn set_speed_bin(&self, bin: u32) {
        inner_of(self).speed_bin = bin;
    }

    pub fn last_fence(&self) -> u32 {
        inner_of(self).fence
    }

    pub fn live_buffers(&self) -> usize {
        inner_of(self).buffers.len()
    }

    pub fn buffer(&self, handle: u32) -> Option<(u64, u64, BufferKind)> {
        inner_of(self).buffers.get(&handle).map(|b| (b.address, b.size, b.kind))
    }

    /// The handles of the buffers of a kind, in order (what a test looks for by what it is, not by its number).
    pub fn handles_of_kind(&self, kind: BufferKind) -> Vec<u32> {
        inner_of(self).buffers.iter().filter(|(_, b)| b.kind == kind).map(|(h, _)| *h).collect()
    }

    /// The handle of the buffer the kernel made of IOSurface `id`, if this connection has one.
    pub fn surface_handle(&self, id: u32) -> Option<u32> {
        inner_of(self).buffers.iter().find(|(_, b)| b.kind == BufferKind::Surface(id)).map(|(h, _)| *h)
    }

    /// The submission a surface was last marked drawn by.
    pub fn drawn(&self, id: u32) -> Option<u32> {
        inner_of(self).drawn.get(&id).copied()
    }

    pub fn submits(&self) -> Vec<RecordedSubmit> {
        inner_of(self).submits.clone()
    }

    pub fn last_submit(&self) -> Option<RecordedSubmit> {
        inner_of(self).submits.last().cloned()
    }

    pub fn calls(&self, selector: u32) -> u64 {
        inner_of(self).calls.get(&selector).copied().unwrap_or(0)
    }

    /// The address the kernel gave a buffer, as a diagnostic.
    pub fn buffer_address(&self, handle: u32) -> Option<u64> {
        inner_of(self).buffers.get(&handle).map(|b| b.address)
    }
}

/// The request in `data`, as its structure: exactly its size, as the transport sends it.
fn request<'a, T: AbiWirePod>(data: &'a mut [u8]) -> Result<&'a mut T, i32> {
    if data.len() != core::mem::size_of::<T>() {
        return Err(K_IORETURN_BAD_ARGUMENT);
    }
    // SAFETY: `T` is `repr(C)` plain data; `data` is aligned for anything (it is the transport's own struct).
    Ok(unsafe { &mut *(data.as_mut_ptr() as *mut T) })
}

impl Inner {
    /// A free handle from `next_buffer` on, as `newBuffer` finds one.
    fn new_handle(&mut self) -> Option<(u32, u64)> {
        for n in 0..8192u32 {
            let i = (self.next_buffer + n) % 8192;
            let handle = i + 1;
            if !self.buffers.contains_key(&handle) {
                return Some((handle, i as u64));
            }
        }
        None
    }

    /// The lowest address in the kernel's range where `size` bytes are free (first fit, as `hakios_gpu_address`).
    fn take_address(&self, size: u64) -> Option<u64> {
        let end = ADDRESSES_START + ADDRESSES_SIZE;
        let mut live: Vec<(u64, u64)> = self.buffers.values().map(|b| (b.address, b.size)).collect();
        live.sort_unstable();
        let mut at = ADDRESSES_START;
        for (address, bytes) in live {
            if address >= at + size || address + bytes <= at {
                continue;
            }
            at = address + bytes;
        }
        (at.checked_add(size)? <= end).then_some(at)
    }

    fn insert_buffer(&mut self, size: u64, kind: BufferKind, backing: Option<Arc<Vec<u8>>>) -> Result<u32, i32> {
        let address = self.take_address(size).ok_or(K_IORETURN_NO_MEMORY)?;
        let (handle, index) = self.new_handle().ok_or(K_IORETURN_NO_MEMORY)?;
        self.next_buffer = (index as u32 + 1) % 8192;
        self.buffers.insert(handle, FakeBuffer { address, size, kind, backing });
        Ok(handle)
    }
}

impl KernelChannel for FakeChannel {
    fn call(&self, selector: u32, data: &mut [u8]) -> Result<(), i32> {
        let mut inner = inner_of(&self.0);
        *inner.calls.entry(selector).or_insert(0) += 1;
        if let Some((s, status)) = inner.fail_next {
            if s == selector {
                inner.fail_next = None;
                return Err(status);
            }
        }
        match selector {
            MSM_GET_PARAM => {
                let req = request::<MsmParam>(data)?;
                let value = match req.param {
                    MSM_PARAM_CHIP_ID => CHIP_ID | (u64::from(inner.speed_bin) << 32),
                    MSM_PARAM_GMEM_SIZE => GMEM_SIZE,
                    MSM_PARAM_GMEM_BASE => 0,
                    MSM_PARAM_UCHE_TRAP_BASE => UCHE_TRAP_BASE,
                    MSM_PARAM_HIGHEST_BANK_BIT => HIGHEST_BANK_BIT,
                    MSM_PARAM_UBWC_SWIZZLE => UBWC_SWIZZLE,
                    MSM_PARAM_MACROTILE_MODE => MACROTILE_MODE,
                    // Turnip reads this one (and takes a change of it for a device lost): 0, as the kernel keeps it.
                    MSM_PARAM_FAULTS => 0,
                    HAKIOS_PARAM_GPU_RECOVERIES => inner.faults,
                    MSM_PARAM_SUSPENDS => 0,
                    MSM_PARAM_VA_START if inner.answers_va => ADDRESSES_START,
                    MSM_PARAM_VA_SIZE if inner.answers_va => ADDRESSES_SIZE,
                    _ => return Err(K_IORETURN_BAD_ARGUMENT),
                };
                req.value = value;
                Ok(())
            }
            MSM_GEM_NEW => {
                let req = request::<MsmGemNew>(data)?;
                let size = round_page(req.size);
                // Linux's msm_gem_new: a cached coherent buffer only where the GPU has the quirk (`gpu_coherent=3`).
                if req.flags & MSM_BO_CACHED_COHERENT != 0 {
                    return Err(K_IORETURN_BAD_ARGUMENT);
                }
                if size == 0 || size > GPU_BUFFER_MAX {
                    return Err(K_IORETURN_BAD_ARGUMENT);
                }
                let backing = Arc::new(vec![0u8; size as usize]);
                req.handle = inner.insert_buffer(size, BufferKind::Owned, Some(backing))?;
                Ok(())
            }
            MSM_GEM_INFO => {
                let req = request::<MsmGemInfo>(data)?;
                let Some(buffer) = inner.buffers.get(&req.handle) else {
                    return Err(K_IORETURN_BAD_ARGUMENT);
                };
                match req.info {
                    MSM_INFO_GET_IOVA => req.value = buffer.address,
                    // "Where a buffer goes is not the program's to choose here" (BoardGPU.cpp `gemInfo`), and no
                    // other information is kept.
                    _ => return Err(K_IORETURN_UNSUPPORTED),
                }
                Ok(())
            }
            DRM_GEM_CLOSE => {
                let req = request::<DrmGemClose>(data)?;
                if inner.buffers.remove(&req.handle).is_none() {
                    return Err(K_IORETURN_BAD_ARGUMENT);
                }
                Ok(())
            }
            HAKIOS_USER_MEMORY => {
                let req = request::<HakiosUserMemory>(data)?;
                if req.address & 0xfff != 0 || req.size & 0xfff != 0 || req.size == 0 || req.size > GPU_BUFFER_MAX {
                    return Err(K_IORETURN_BAD_ARGUMENT);
                }
                req.handle = inner.insert_buffer(req.size, BufferKind::User, None)?;
                Ok(())
            }
            HAKIOS_SURFACE => {
                let req = request::<HakiosSurface>(data)?;
                let Some(surface) = inner.surfaces.get(&req.surface) else {
                    return Err(K_IORETURN_NOT_FOUND);
                };
                let asked = req.handle;
                req.size = surface.buffer_bytes;
                req.offset = 0;
                req.row_bytes = surface.row_bytes;
                req.width = surface.width;
                req.height = surface.height;
                req.pixel_format = 0x42475241;
                req.planes = 1;
                req.handle = 0;
                if asked == HAKIOS_DESCRIBE {
                    return Ok(());
                }
                // "A surface that is a buffer of this client's already is that buffer again."
                if let Some((handle, _)) = inner.buffers.iter().find(|(_, b)| b.kind == BufferKind::Surface(req.surface)) {
                    let handle = *handle;
                    req.handle = handle;
                    return Ok(());
                }
                let (bytes, backing) = (surface.buffer_bytes, surface.backing.clone());
                req.handle = inner.insert_buffer(bytes, BufferKind::Surface(req.surface), Some(backing))?;
                Ok(())
            }
            MSM_SUBMITQUEUE_NEW => {
                let req = request::<MsmSubmitqueue>(data)?;
                inner.next_queue += 1;
                req.id = inner.next_queue;
                Ok(())
            }
            MSM_SUBMITQUEUE_CLOSE => {
                request::<MsmSubmitqueue>(data)?;
                Ok(())
            }
            MSM_GEM_SUBMIT => {
                let req = request::<MsmGemSubmit>(data)?;
                // SAFETY: the transport keeps its two arrays where `req` names them for this call.
                let (bos, cmds) = match unsafe {
                    (
                        copy_in::<MsmGemSubmitBo>(req.bos, req.nr_bos as usize),
                        copy_in::<MsmGemSubmitCmd>(req.cmds, req.nr_cmds as usize),
                    )
                } {
                    (Some(bos), Some(cmds)) => (bos, cmds),
                    _ => return Err(K_IORETURN_VM_ERROR),
                };
                if cmds.is_empty() || cmds.len() > GPU_SUBMIT_CMDS || bos.is_empty() || bos.len() > GPU_SUBMIT_BOS {
                    return Err(K_IORETURN_BAD_ARGUMENT);
                }
                let mut taken = 0usize;
                for cmd in &cmds {
                    if cmd.type_ != MSM_SUBMIT_CMD_BUF {
                        continue;
                    }
                    let Some(named) = bos.get(cmd.submit_idx as usize) else {
                        return Err(K_IORETURN_BAD_ARGUMENT);
                    };
                    let Some(buffer) = inner.buffers.get(&named.handle) else {
                        return Err(K_IORETURN_BAD_ARGUMENT);
                    };
                    if cmd.nr_relocs != 0
                        || (cmd.size & 3) != 0
                        || (cmd.submit_offset & 3) != 0
                        || u64::from(cmd.submit_offset) + u64::from(cmd.size) > buffer.size
                        || u64::from(cmd.size) / 4 > GPU_IB_WORDS_MOST
                    {
                        return Err(K_IORETURN_BAD_ARGUMENT);
                    }
                    taken += 1;
                }
                if taken == 0 {
                    return Err(K_IORETURN_BAD_ARGUMENT);
                }
                inner.fence = inner.fence.wrapping_add(1).max(1);
                let fence = inner.fence;
                if inner.auto_complete {
                    inner.done = fence;
                }
                for named in &bos {
                    if let Some(buffer) = inner.buffers.get(&named.handle) {
                        if named.flags & MSM_SUBMIT_BO_WRITE != 0 {
                            if let BufferKind::Surface(id) = buffer.kind {
                                inner.drawn.insert(id, fence);
                            }
                        }
                    }
                }
                inner.submits.push(RecordedSubmit { queueid: req.queueid, bos, cmds, fence });
                req.fence = fence;
                Ok(())
            }
            MSM_WAIT_FENCE => {
                let req = request::<MsmWaitFence>(data)?;
                // "a fence that was never issued is never done: refuse it"
                if (req.fence as i32).wrapping_sub(inner.fence as i32) > 0 {
                    return Err(K_IORETURN_BAD_ARGUMENT);
                }
                let deadline = u64::try_from(req.timeout.seconds).unwrap_or(0)
                    .saturating_mul(1_000_000_000)
                    .saturating_add(u64::try_from(req.timeout.nanoseconds).unwrap_or(0));
                loop {
                    if (inner.done as i32).wrapping_sub(req.fence as i32) >= 0 {
                        return Ok(());
                    }
                    if inner.reported {
                        return Err(K_IORETURN_TIMEOUT);
                    }
                    if translate::monotonic_ns() >= deadline {
                        return Err(K_IORETURN_TIMEOUT);
                    }
                    // As `gpuWait`: the lock let go of while waiting, taken again to look.
                    drop(inner);
                    std::thread::sleep(Duration::from_micros(200));
                    inner = inner_of(&self.0);
                }
            }
            _ => Err(K_IORETURN_UNSUPPORTED),
        }
    }

    fn map_memory(&self, handle: u32) -> Result<(*mut u8, usize), i32> {
        let mut inner = inner_of(&self.0);
        let Some(buffer) = inner.buffers.get(&handle) else {
            return Err(K_IORETURN_BAD_ARGUMENT);
        };
        let (address, bytes, keep) = match &buffer.backing {
            // The kernel's memory: where it is; kept alive by the mapping (`*memory = b->memory->retain()`).
            Some(backing) => (backing.as_ptr() as *mut u8, backing.len(), Some(backing.clone())),
            // The caller's pages: where they are in the caller.
            None => (buffer.address as *mut u8, buffer.size as usize, None),
        };
        if let Some(keep) = keep {
            inner.mapped.push((address as usize, keep));
        }
        Ok((address, bytes))
    }

    fn unmap_memory(&self, _handle: u32, address: *mut u8) -> Result<(), i32> {
        inner_of(&self.0).mapped.retain(|(at, _)| *at != address as usize);
        Ok(())
    }

    fn close(&self) {
        let mut inner = inner_of(&self.0);
        inner.mapped.clear();
        inner.buffers.clear();
    }
}

/// `GET_STATUS` as the model answers it, for a test that wants the numbers without a connection.
pub fn status_of(kernel: &FakeKernel) -> NativeAdrenoAbiStatus {
    NativeAdrenoAbiStatus { faults: inner_of(kernel).faults, suspends: 0 }
}
