// SPDX-License-Identifier: MIT
//! The kernel's protocol: the requests of `HakiosGPUUserClient` (drivers/iokit/BoardGPU.cpp of the port's kernel).
//!
//! A request is one selector of the user client; its structure goes in and the same structure comes back
//! (`IOConnectCallStructMethod`). The numbers are Linux's msm ioctl numbers (the low byte), and four of the port's
//! own (0x7b..0x7f). Every structure below is laid out as the kernel's C++ lays it out (`#[repr(C)]`), and the sizes
//! are checked against `sizeof` at compile time at the bottom of this file. The comment beside each says where, in
//! BoardGPU.cpp at the commit this was written against (2026-12-23), it comes from.

use core::mem::size_of;

use crate::abi::{as_bytes, as_bytes_mut, AbiWirePod};

/// The IOKit service of the GPU (`setName("HakiosGPU")`, BoardGPU.cpp `HakiosGPU::start`).
pub const GPU_SERVICE_NAME: &str = "HakiosGPU";

/// `IOServiceOpen`'s type: 0 is the one interface there is (hakios.drm.c opens with 0 too).
pub const GPU_OPEN_TYPE: u32 = 0;

// The selectors (`enum { kDrmGemClose, kMsm..., kHakios... }`, BoardGPU.cpp:86-105).
pub const DRM_GEM_CLOSE: u32 = 0x09;
pub const MSM_GET_PARAM: u32 = 0x40;
pub const MSM_SET_PARAM: u32 = 0x41;
pub const MSM_GEM_NEW: u32 = 0x42;
pub const MSM_GEM_INFO: u32 = 0x43;
pub const MSM_GEM_CPU_PREP: u32 = 0x44;
pub const MSM_GEM_CPU_FINI: u32 = 0x45;
pub const MSM_GEM_SUBMIT: u32 = 0x46;
pub const MSM_WAIT_FENCE: u32 = 0x47;
pub const MSM_GEM_MADVISE: u32 = 0x48;
pub const MSM_SUBMITQUEUE_NEW: u32 = 0x4a;
pub const MSM_SUBMITQUEUE_CLOSE: u32 = 0x4b;
pub const MSM_SUBMITQUEUE_QUERY: u32 = 0x4c;
/// Pages of the caller's own as a buffer, by address (Linux's userptr).
pub const HAKIOS_USER_MEMORY: u32 = 0x7b;
/// An IOSurface's memory as a buffer, by the surface's ID.
pub const HAKIOS_SURFACE: u32 = 0x7e;

/// `kHakiosDescribe` of a surface: asked what the buffer would be like, none is made (BoardGPU.cpp:215).
pub const HAKIOS_DESCRIBE: u32 = 0xffff_ffff;

// `msm_param.param` (Linux msm_drm.h MSM_PARAM_*; adreno7_gpu_parameter answers them).
pub const MSM_PARAM_GMEM_SIZE: u32 = 0x02;
pub const MSM_PARAM_CHIP_ID: u32 = 0x03;
pub const MSM_PARAM_GMEM_BASE: u32 = 0x06;
pub const MSM_PARAM_FAULTS: u32 = 0x09;
pub const MSM_PARAM_SUSPENDS: u32 = 0x0a;
pub const MSM_PARAM_VA_START: u32 = 0x0e;
pub const MSM_PARAM_VA_SIZE: u32 = 0x0f;
pub const MSM_PARAM_HIGHEST_BANK_BIT: u32 = 0x10;
pub const MSM_PARAM_UBWC_SWIZZLE: u32 = 0x12;
pub const MSM_PARAM_MACROTILE_MODE: u32 = 0x13;
pub const MSM_PARAM_UCHE_TRAP_BASE: u32 = 0x14;
/// Not Linux's: the port's own (2026-12-23), how many times the 3D core was recovered in this run
/// (`adreno7_gpu_recover`, boot-arg `gpu_recover=1`). `MSM_PARAM_FAULTS` stays 0 for Turnip's sake (it takes a change
/// of it for a device lost), so NativeMetal's fault count is read here; a kernel without the parameter refuses it,
/// and no fault is ever reported.
pub const HAKIOS_PARAM_GPU_RECOVERIES: u32 = 0x100;

/// `msm_gem_new.flags`: a buffer cached for the processor and coherent with the core (only with boot-args
/// `gpu_cached=1 gpu_coherent=3`; refused otherwise). Not asked for by this transport.
pub const MSM_BO_CACHED_COHERENT: u32 = 0x0008_0000;

/// `msm_gem_info.info`.
pub const MSM_INFO_GET_IOVA: u32 = 1;

/// `msm_gem_submit_cmd.type`: an indirect buffer for the 3D core to run.
pub const MSM_SUBMIT_CMD_BUF: u32 = 1;

/// A submission's buffer flags (`msm_gem_submit_bo.flags`).
pub const MSM_SUBMIT_BO_READ: u32 = 0x0001;
pub const MSM_SUBMIT_BO_WRITE: u32 = 0x0002;

/// The kernel's limits (BoardGPU.cpp `GPU_BUFFER_MAX`, `GPU_SUBMIT_CMDS`, `GPU_SUBMIT_BOS`, `GPU_IB_WORDS_MOST`).
pub const GPU_BUFFER_MAX: u64 = 256 << 20;
pub const GPU_SUBMIT_CMDS: usize = 384;
pub const GPU_SUBMIT_BOS: usize = 8192;
pub const GPU_IB_WORDS_MOST: u64 = 0xfffff;
pub const KERNEL_PAGE: u64 = 4096;

// IOReturn.h, as the i32 the IOKit functions return.
pub const K_IORETURN_SUCCESS: i32 = 0;
pub const K_IORETURN_NO_MEMORY: i32 = 0xe000_02bdu32 as i32;
pub const K_IORETURN_BAD_ARGUMENT: i32 = 0xe000_02c2u32 as i32;
pub const K_IORETURN_NOT_OPEN: i32 = 0xe000_02cdu32 as i32;
pub const K_IORETURN_UNSUPPORTED: i32 = 0xe000_02c7u32 as i32;
pub const K_IORETURN_VM_ERROR: i32 = 0xe000_02c8u32 as i32;
pub const K_IORETURN_BUSY: i32 = 0xe000_02d5u32 as i32;
pub const K_IORETURN_TIMEOUT: i32 = 0xe000_02d6u32 as i32;
pub const K_IORETURN_NOT_READY: i32 = 0xe000_02d8u32 as i32;
pub const K_IORETURN_NOT_FOUND: i32 = 0xe000_02f0u32 as i32;

/// What IOReturn.h calls a status, for the log of a refusal: " (Unsupported)" after the number; "" for one that is
/// not in the header's common list (the iPhoneOS 16.5 SDK's `iokit_common_err` entries, in its order).
pub const fn ioreturn_name(status: i32) -> &'static str {
    match status as u32 {
        0 => " (Success)",
        0xe00002bc => " (Error)", // general error
        0xe00002bd => " (NoMemory)", // can't allocate memory
        0xe00002be => " (NoResources)", // resource shortage
        0xe00002bf => " (IPCError)", // error during IPC
        0xe00002c0 => " (NoDevice)", // no such device
        0xe00002c1 => " (NotPrivileged)", // privilege violation
        0xe00002c2 => " (BadArgument)", // invalid argument
        0xe00002c3 => " (LockedRead)", // device read locked
        0xe00002c4 => " (LockedWrite)", // device write locked
        0xe00002c5 => " (ExclusiveAccess)", // exclusive access and
        0xe00002c6 => " (BadMessageID)", // sent/received messages
        0xe00002c7 => " (Unsupported)", // unsupported function
        0xe00002c8 => " (VMError)", // misc. VM failure
        0xe00002c9 => " (InternalError)", // internal error
        0xe00002ca => " (IOError)", // General I/O error
        0xe00002cc => " (CannotLock)", // can't acquire lock
        0xe00002cd => " (NotOpen)", // device not open
        0xe00002ce => " (NotReadable)", // read not supported
        0xe00002cf => " (NotWritable)", // write not supported
        0xe00002d0 => " (NotAligned)", // alignment error
        0xe00002d1 => " (BadMedia)", // Media Error
        0xe00002d2 => " (StillOpen)", // device(s) still open
        0xe00002d3 => " (RLDError)", // rld failure
        0xe00002d4 => " (DMAError)", // DMA failure
        0xe00002d5 => " (Busy)", // Device Busy
        0xe00002d6 => " (Timeout)", // I/O Timeout
        0xe00002d7 => " (Offline)", // device offline
        0xe00002d8 => " (NotReady)", // not ready
        0xe00002d9 => " (NotAttached)", // device not attached
        0xe00002da => " (NoChannels)", // no DMA channels left
        0xe00002db => " (NoSpace)", // no space for data
        0xe00002dd => " (PortExists)", // port already exists
        0xe00002de => " (CannotWire)", // can't wire down
        0xe00002df => " (NoInterrupt)", // no interrupt attached
        0xe00002e0 => " (NoFrames)", // no DMA frames enqueued
        0xe00002e1 => " (MessageTooLarge)", // oversized msg received
        0xe00002e2 => " (NotPermitted)", // not permitted
        0xe00002e3 => " (NoPower)", // no power to device
        0xe00002e4 => " (NoMedia)", // media not present
        0xe00002e5 => " (UnformattedMedia)", // media not formatted
        0xe00002e6 => " (UnsupportedMode)", // no such mode
        0xe00002e7 => " (Underrun)", // data underrun
        0xe00002e8 => " (Overrun)", // data overrun
        0xe00002e9 => " (DeviceError)", // the device is not working properly!
        0xe00002ea => " (NoCompletion)", // a completion routine is required
        0xe00002eb => " (Aborted)", // operation aborted
        0xe00002ec => " (NoBandwidth)", // bus bandwidth would be exceeded
        0xe00002ed => " (NotResponding)", // device not responding
        0xe00002ee => " (IsoTooOld)", // isochronous I/O request for distant past!
        0xe00002ef => " (IsoTooNew)", // isochronous I/O request for distant future
        0xe00002f0 => " (NotFound)", // data was not found
        0xe0000001 => " (Invalid)", // should never be seen
        _ => "",
    }
}

/// `kIOMapAnywhere` of IOConnectMapMemory64.
pub const K_IO_MAP_ANYWHERE: u32 = 1;

/// `struct msm_timespec` (BoardGPU.cpp:107): an absolute time of the caller's CLOCK_MONOTONIC.
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct MsmTimespec {
    pub seconds: i64,
    pub nanoseconds: i64,
}

/// `struct msm_param` (BoardGPU.cpp:110).
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct MsmParam {
    pub pipe: u32,
    pub param: u32,
    pub value: u64,
    pub len: u32,
    pub pad: u32,
}

/// `struct msm_gem_new` (BoardGPU.cpp:115).
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct MsmGemNew {
    pub size: u64,
    pub flags: u32,
    pub handle: u32,
}

/// `struct msm_gem_info` (BoardGPU.cpp:119).
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct MsmGemInfo {
    pub handle: u32,
    pub info: u32,
    pub value: u64,
    pub len: u32,
    pub pad: u32,
}

/// `struct msm_gem_submit_cmd` (BoardGPU.cpp:128): one command buffer, inside the buffer `submit_idx` names.
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct MsmGemSubmitCmd {
    pub type_: u32,
    pub submit_idx: u32,
    pub submit_offset: u32,
    pub size: u32,
    pub pad: u32,
    pub nr_relocs: u32,
    pub relocs: u64,
}

/// `struct msm_gem_submit_bo` (BoardGPU.cpp:132): a buffer a submission names.
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct MsmGemSubmitBo {
    pub flags: u32,
    pub handle: u32,
    pub presumed: u64,
}

/// `struct msm_gem_submit` (BoardGPU.cpp:136). `bos` and `cmds` are addresses in the caller's memory of arrays the
/// kernel copies in itself (`copyin`), of `nr_bos` `MsmGemSubmitBo` and `nr_cmds` `MsmGemSubmitCmd`.
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct MsmGemSubmit {
    pub flags: u32,
    pub fence: u32,
    pub nr_bos: u32,
    pub nr_cmds: u32,
    pub bos: u64,
    pub cmds: u64,
    pub fence_fd: i32,
    pub queueid: u32,
    pub in_syncobjs: u64,
    pub out_syncobjs: u64,
    pub nr_in_syncobjs: u32,
    pub nr_out_syncobjs: u32,
    pub syncobj_stride: u32,
    pub pad: u32,
}

/// `struct msm_wait_fence` (BoardGPU.cpp:144): until `timeout` (the caller's CLOCK_MONOTONIC; now or past: one look).
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct MsmWaitFence {
    pub fence: u32,
    pub flags: u32,
    pub timeout: MsmTimespec,
    pub queueid: u32,
}

/// `struct msm_submitqueue` (BoardGPU.cpp:152): `kMsmSubmitQueueNew` answers the id; close takes it too.
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct MsmSubmitqueue {
    pub flags: u32,
    pub prio: u32,
    pub id: u32,
}

/// `struct drm_gem_close` (BoardGPU.cpp:159).
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct DrmGemClose {
    pub handle: u32,
    pub pad: u32,
}

/// `struct hakios_user_memory` (BoardGPU.cpp:162): `size` bytes of the caller's memory from `address` (both in
/// whole pages) as a buffer. Back: the buffer.
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct HakiosUserMemory {
    pub address: u64,
    pub size: u64,
    pub handle: u32,
    pub flags: u32,
}

/// `struct hakios_surface` (BoardGPU.cpp:180): the memory of the IOSurface of ID `surface` as a buffer. `handle` 0:
/// make it (back: the handle); `kHakiosDescribe`: say what it is and make none.
#[repr(C)]
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct HakiosSurface {
    pub surface: u32,
    pub handle: u32,
    pub size: u64,
    pub offset: u32,
    pub row_bytes: u32,
    pub width: u32,
    pub height: u32,
    pub pixel_format: u32,
    pub planes: u32,
}

// SAFETY: every type above is a `#[repr(C)]` struct of plain integers, built from `Default` (so its padding is zero),
// and every bit pattern of it is a valid value.
unsafe impl AbiWirePod for MsmTimespec {}
unsafe impl AbiWirePod for MsmParam {}
unsafe impl AbiWirePod for MsmGemNew {}
unsafe impl AbiWirePod for MsmGemInfo {}
unsafe impl AbiWirePod for MsmGemSubmitCmd {}
unsafe impl AbiWirePod for MsmGemSubmitBo {}
unsafe impl AbiWirePod for MsmGemSubmit {}
unsafe impl AbiWirePod for MsmWaitFence {}
unsafe impl AbiWirePod for MsmSubmitqueue {}
unsafe impl AbiWirePod for DrmGemClose {}
unsafe impl AbiWirePod for HakiosUserMemory {}
unsafe impl AbiWirePod for HakiosSurface {}

/// The bytes of a request, as the kernel's `memcpy(&r, args->structureInput, size)` will read them.
#[inline]
pub fn request_bytes<T: AbiWirePod>(value: &T) -> &[u8] {
    as_bytes(value)
}

/// The bytes of a request the kernel writes its answer into.
#[inline]
pub fn request_bytes_mut<T: AbiWirePod>(value: &mut T) -> &mut [u8] {
    as_bytes_mut(value)
}

// The sizes the kernel's C++ computes for the same structures (a request's size is what tells the kernel how much to
// copy: `size = args->structureInputSize`, BoardGPU.cpp:2339).
const _: () = {
    assert!(size_of::<MsmTimespec>() == 16);
    assert!(size_of::<MsmParam>() == 24);
    assert!(size_of::<MsmGemNew>() == 16);
    assert!(size_of::<MsmGemInfo>() == 24);
    assert!(size_of::<MsmGemSubmitCmd>() == 32);
    assert!(size_of::<MsmGemSubmitBo>() == 16);
    assert!(size_of::<MsmGemSubmit>() == 72);
    assert!(size_of::<MsmWaitFence>() == 32);
    assert!(size_of::<MsmSubmitqueue>() == 12);
    assert!(size_of::<DrmGemClose>() == 8);
    assert!(size_of::<HakiosUserMemory>() == 24);
    assert!(size_of::<HakiosSurface>() == 40);
};
