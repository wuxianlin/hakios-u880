// SPDX-License-Identifier: MIT
//! What upstream's code holds and calls: the transport, the raw functions of its lock-free paths, and the C
//! functions the Metal frontend calls (the port's patch to the frontend declares them).
//!
//! Upstream's `transport::iokit` module has exactly this surface: `IoKitAdrenoTransport` with `open`,
//! `raw_connect`, `wait_fence_handle`, `is_mailbox`; and `call_tunnel_raw`, `map_cpu_view_raw`,
//! `unmap_cpu_view_raw`, `wait_fence_tunnel_raw`, `poll_status_tunnel_raw`, each taking the `(connect, selector)`
//! the transport named. The port's patch to upstream makes that module a re-export of this one under cargo feature
//! `hakios-adreno7`; the trait upstream's backend wants (`XnuAdrenoTransport`) is upstream's own, and is
//! implemented for [`HakiosTransport`] in that patch.

use core::ffi::c_char;
use std::sync::Arc;

use crate::abi::NativeAdrenoAbiStatus;
use crate::registry::{self, Conn};
use crate::translate::{self, Error};

/// The connection to our kernel's GPU, in upstream's name for it (`IoKitAdrenoTransport`).
///
/// `connect` is the IOKit connection's name (a number of a test's choosing for a model of the kernel); every raw
/// call names its connection by it (module `registry`), which is why a `Copy` of this struct is all a thread needs.
pub struct HakiosTransport {
    connect: u32,
}

// SAFETY: a connection's name is an integer; the kernel takes what lock each call needs.
unsafe impl Send for HakiosTransport {}

impl std::fmt::Debug for HakiosTransport {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("HakiosTransport").field("connect", &self.connect).finish()
    }
}

impl HakiosTransport {
    /// Opens the GPU: Metal's `initWithAcceleratorPort:` hands the plug-in the `IOAcceleratorES` service's port, and
    /// on this kernel the GPU is another service, found by its name and checked by what it answers
    /// (`iokit::open_channel_with`: every refusal of it is remembered for `nm_v2_hakios_last_error`).
    #[cfg(any(target_os = "ios", target_os = "macos"))]
    pub fn open(accelerator_port: u32) -> Result<Self, Error> {
        let _ = accelerator_port;
        let (connect, _channel) = crate::iokit::open_channel()?;
        Ok(Self { connect })
    }

    /// The same opening over calls of one's own (a model of IOKit's, in a test).
    pub fn open_with(io: Arc<dyn crate::iokit::IokitCalls>) -> Result<Self, Error> {
        let (connect, _channel) = crate::iokit::open_channel_with(io)?;
        Ok(Self { connect })
    }

    /// A connection that was made already, by the number it was registered under: a model of the kernel on a build
    /// host (`translate::attach`).
    pub fn from_connect(connect: u32) -> Result<Self, Error> {
        registry::get(connect).ok_or(Error::InvalidArgument("no such connection"))?;
        Ok(Self { connect })
    }

    /// The connection's name, for the raw calls.
    pub const fn raw_connect(&self) -> u32 {
        self.connect
    }

    /// `(connect, selector)` for upstream's lock-free `WAIT_FENCE`. The selector is 0: there is no tunnel here.
    pub const fn wait_fence_handle(&self) -> Option<(u32, u32)> {
        Some((self.connect, 0))
    }

    /// UniXNU's `0xC0DE` mailbox, a fallback of its kernel's: never here.
    pub const fn is_mailbox(&self) -> bool {
        false
    }

    /// The connection, for a diagnostic.
    pub fn conn(&self) -> Option<Arc<Conn>> {
        registry::get(self.connect)
    }
}

impl Drop for HakiosTransport {
    /// The connection is closed with the transport (`IOServiceClose`). A thread that still holds the connection's
    /// table through an `Arc` finds the channel closed: its calls are answered `kIOReturnNotOpen`, nothing more.
    fn drop(&mut self) {
        registry::remove(self.connect);
    }
}

/// One ABI method through a `connect` (upstream's `call_tunnel_raw`).
pub fn call_tunnel_raw(
    connect: u32,
    selector: u32,
    abi_method: u32,
    input: &[u8],
    output: &mut [u8],
) -> Result<usize, Error> {
    let _ = selector;
    // A refusal is remembered (`nm_v2_hakios_last_error`): upstream's device creation throws its errors away, and
    // a tablet that is handed no device had nothing to say (2026-12-23).
    translate::call(&translate::conn(connect)?, abi_method, input, output).inspect_err(|e| {
        crate::iokit::note_error(&format!("ABI method {abi_method}"), e)
    })
}

/// A buffer's client memory (upstream's `map_cpu_view_raw`).
pub fn map_cpu_view_raw(connect: u32, token: u32) -> Result<(*mut u8, usize), Error> {
    translate::map_cpu_view(&translate::conn(connect)?, token)
}

/// Upstream's `unmap_cpu_view_raw`.
pub fn unmap_cpu_view_raw(connect: u32, token: u32, address: *mut u8) -> Result<(), Error> {
    translate::unmap_cpu_view(&translate::conn(connect)?, token, address)
}

/// Upstream's `wait_fence_tunnel_raw`: no lock of the device held, and none of the connection's table either.
pub fn wait_fence_tunnel_raw(
    connect: u32,
    selector: u32,
    fence_value: u64,
    timeout_ns: u64,
) -> Result<(), Error> {
    let _ = selector;
    translate::wait_fence_raw(connect, fence_value, timeout_ns)
}

/// Upstream's `poll_status_tunnel_raw`.
pub fn poll_status_tunnel_raw(connect: u32, selector: u32) -> Result<NativeAdrenoAbiStatus, Error> {
    let _ = selector;
    translate::poll_status(&translate::conn(connect)?)
}

/// The frontend names an IOSurface before it asks for the memory at its address: `surface_id` is mapped in this
/// process at `base`, for `bytes`. `BO_IMPORT` gives the kernel the surface by its ID then, not the pages: the
/// kernel knows what is drawn into it and what shows it (BoardGPU.cpp `surfaceBuffer`). The note is good for an
/// import at `base` alone, and for as long as a buffer imported by it is the kernel's (`registry`).
///
/// # Safety
/// `base` must be where that surface is mapped, for as long as buffers are imported from it.
#[unsafe(no_mangle)]
pub extern "C" fn nm_v2_hakios_note_iosurface(base: u64, bytes: u64, surface_id: u32) {
    registry::note_iosurface(base, bytes, surface_id);
}

/// The frontend let an IOSurface go: its note is of no use, and its address will be another surface's one day. (The
/// frontend as patched does not call it: a note goes by itself with the last buffer imported by it,
/// `registry::forget_surface`.)
#[unsafe(no_mangle)]
pub extern "C" fn nm_v2_hakios_forget_iosurface(surface_id: u32) {
    registry::forget_iosurface(surface_id);
}

/// The last error of the transport in this process (`iokit::last_error`): what it was doing and what was answered,
/// NUL-terminated in `buf`; its length without the NUL, 0 when there is none or no room. For the frontend to say
/// why a device was not made (`nm_v2_device_create` answers a number alone).
#[unsafe(no_mangle)]
pub extern "C" fn nm_v2_hakios_last_error(buf: *mut c_char, cap: u32) -> u32 {
    if buf.is_null() || cap < 2 {
        return 0;
    }
    // SAFETY: the caller has `cap` bytes of this process at `buf` to write to.
    let room = unsafe { core::slice::from_raw_parts_mut(buf as *mut u8, cap as usize) };
    room[0] = 0;
    let Some(text) = crate::iokit::last_error() else { return 0 };
    let bytes = text.as_bytes();
    let n = bytes.len().min(room.len() - 1);
    room[..n].copy_from_slice(&bytes[..n]);
    room[n] = 0;
    n as u32
}

/// Writes what went over each open connection (module `registry`: the counters) into `buf` as one NUL-terminated
/// line, and returns its length without the NUL; 0 when there is no room or nothing to say. For the log of a run
/// on the tablet: the line the frontend prints beside its own (`nm_v2_hakios_stats_line`).
#[unsafe(no_mangle)]
pub extern "C" fn nm_v2_hakios_stats_line(buf: *mut c_char, cap: u32) -> u32 {
    if buf.is_null() || cap < 2 {
        return 0;
    }
    // SAFETY: the caller has `cap` bytes of this process at `buf` to write to.
    let room = unsafe { core::slice::from_raw_parts_mut(buf as *mut u8, cap as usize) };
    let mut text = String::new();
    for (connect, conn) in registry::connections() {
        let stats = registry::stats_of(&conn);
        if stats.calls == 0 {
            continue;
        }
        if !text.is_empty() {
            text.push_str(" | ");
        }
        text.push_str(&format!("connect {connect:#x}: {stats}"));
    }
    let bytes = text.as_bytes();
    let n = bytes.len().min(room.len() - 1);
    room[..n].copy_from_slice(&bytes[..n]);
    room[n] = 0;
    n as u32
}
