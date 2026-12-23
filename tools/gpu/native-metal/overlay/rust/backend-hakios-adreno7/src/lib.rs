// SPDX-License-Identifier: MIT
//! NativeAdrenoABI v2 -- the 21 methods NativeMetal speaks to a kernel -- over the GPU user client of the port's own
//! kernel (`HakiosGPUUserClient`, drivers/iokit/BoardGPU.cpp of hakios-xnu-kernel), for the Alldocube U880's Adreno 732.
//!
//! Upstream NativeMetal (`rust/backend-xnu-adreno`) was written for UniXNU's kernel, whose `AGXAccelerator` user client
//! carries each ABI method through one IOKit selector as `{magic, method, payload}`, and whose kernel gives every client
//! page tables of its own (the client picks each buffer's GPU address). Our kernel speaks Linux msm's requests instead,
//! one selector each, and has one page table for every client: the kernel picks the addresses. So the translation is
//! not a tunnel but this:
//!
//! | ABI v2 | our kernel |
//! | --- | --- |
//! | `BO_ALLOC` | `MSM_GEM_NEW` |
//! | `BO_MAP` (asks for an address) | answers the address the kernel gave at `GEM_NEW` (`MSM_GEM_INFO`); upstream uses the reply |
//! | `BO_IMPORT` (host memory) | `HAKIOS_SURFACE` for an IOSurface the frontend named (`note_iosurface`), else `HAKIOS_USER_MEMORY` |
//! | `BO_CPU_MAP` / `map_cpu_view` | client memory of the type that is the handle (`IOConnectMapMemory64`) |
//! | `BO_FREE` | `DRM_GEM_CLOSE` |
//! | `SUBMIT` (IBs, and the touched imports of the scoped form) | `MSM_GEM_SUBMIT`: the IBs as commands, every buffer named |
//! | `WAIT_FENCE` (relative) | `MSM_WAIT_FENCE` (absolute, at most 5 s a kernel wait) in slices |
//! | `QUERY`, `GET_DEVICE_INFO` | answered here, the hardware's numbers asked of `MSM_GET_PARAM` |
//! | `GET_STATUS` | `MSM_PARAM_FAULTS` / `SUSPENDS` |
//! | the manifest submits, metadata, notes, the scanout handoff | not offered (`kIOReturnUnsupported`): upstream falls back |
//!
//! Everything here is plain functions over a [`KernelChannel`], so the translation is tested on a build host against
//! a model of the kernel ([`fake`]); and the channel itself is written over the calls of IOKit as one trait
//! ([`iokit::IokitCalls`]): the framework's functions on Apple, a model of them in a test. `abi.rs` is upstream's own
//! file, included by path: one source of truth for the wire layouts.

#![warn(missing_debug_implementations)]

pub mod protocol;

#[path = "../../backend-xnu-adreno/src/abi.rs"]
pub mod abi;

mod channel;
/// The channel over IOKit, written once for Apple and for a model of IOKit (so that the GPU's being found and opened
/// is tested on a build host too).
pub mod iokit;
pub mod registry;
pub mod translate;
pub mod transport;

#[cfg(feature = "fake-kernel")]
pub mod fake;

pub use channel::KernelChannel;
pub use registry::{Conn, ConnStats, SurfaceNote};
pub use translate::{call, open_on_channel, Error};
pub use transport::HakiosTransport;

/// A kern_return_t / IOReturn, as the integer the IOKit functions give.
pub type Status = i32;
