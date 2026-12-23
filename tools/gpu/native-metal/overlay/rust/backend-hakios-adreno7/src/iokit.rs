// SPDX-License-Identifier: MIT
//! The kernel's channel on Apple targets: IOKit -- and on every target the making of that channel, written once over
//! the calls it makes, that a test may stand in for.
//!
//! IOKit's functions are behind one trait, [`IokitCalls`]: on Apple the framework's own ([`RealIokit`]); in a test a
//! model (`fake::FakeIokit`), which answers as the framework does -- no service for a main port that is no port, a
//! refusal as its number. The channel ([`IoKitChannel`]) and the finding of the GPU ([`open_channel_with`]) are written
//! over that trait alone, so that the first calls a device makes are tested on a build host too. They were not until
//! 2026-12-23: this file was Apple-only, and the tests stood a model of the kernel in below the channel. The one call
//! never made anywhere was the one that was wrong: the GPU was looked for through `0xffffffff` where IOKit takes
//! `kIOMainPortDefault` (0), and the tablet was handed no device, without a word (REPORT.md §i).
//!
//! The GPU is found by its service's name (`HakiosGPU`) and checked by what it answers to the first parameters asked
//! (`translate::open_on_channel`): the port Metal hands the plug-in (`IOAcceleratorES`, "sgx") is a service without a
//! user client, not the GPU.

use core::ffi::CStr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};

use crate::channel::KernelChannel;
use crate::protocol as k;
use crate::translate::{self, Error};
use crate::Status;

/// `kIOMainPortDefault` (IOKit/IOKitLib.h): what the functions of IOKit take for "this task's main port" ("Pass
/// kIOMainPortDefault to look up the default main port"; a port of the caller's own, from `IOMainPort()`, otherwise).
/// hakios.drm.c, darwin_drm.c and metal_drv_test.m pass 0; `0xffffffff` is `MACH_PORT_DEAD`, a port of nobody's.
pub const MAIN_PORT_DEFAULT: u32 = 0;

/// The last error of the transport in this process: what it was doing and what was answered. Set where a call fails
/// at open or in an ABI method ([`note_error`]); read by the frontend when it is handed no device, through
/// `nm_v2_hakios_last_error`. A failure of the kernel connection was silent before (2026-12-23): nothing said why.
static LAST_ERROR: Mutex<Option<String>> = Mutex::new(None);

/// Remembers `what` as the last error, with where it happened (`step`).
pub fn note_error(step: &str, what: impl std::fmt::Display) {
    let text = format!("{step}: {what}");
    if let Ok(mut last) = LAST_ERROR.lock() {
        *last = Some(text);
    }
}

/// The last error as [`note_error`] wrote it.
pub fn last_error() -> Option<String> {
    LAST_ERROR.lock().ok().and_then(|last| last.clone())
}

/// IOKit's functions, as the channel uses them (IOKit/IOKitLib.h; mach/mach_init.h).
pub trait IokitCalls: Send + Sync {
    /// `mach_task_self()`.
    fn task_self(&self) -> u32;
    /// `IOServiceMatching(name)` given to `IOServiceGetMatchingService(main_port, ...)`: the service's port, 0 when
    /// there is none.
    fn matching_service(&self, main_port: u32, name: &CStr) -> u32;
    /// `IOServiceOpen`: the user client of `service`, of type `open_type`, for `owning_task`; its connection in `connect`.
    fn service_open(&self, service: u32, owning_task: u32, open_type: u32, connect: &mut u32) -> Status;
    /// `IOServiceClose`.
    fn service_close(&self, connect: u32) -> Status;
    /// `IOObjectRelease`.
    fn object_release(&self, object: u32) -> Status;
    /// `IOConnectCallStructMethod`: the request's structure goes in and the answer comes back into the same bytes.
    fn call_struct_method(&self, connect: u32, selector: u32, data: &mut [u8]) -> Status;
    /// `IOConnectMapMemory64`: the client memory of type `memory_type`, anywhere in `into_task`.
    fn connect_map_memory_64(
        &self,
        connect: u32,
        memory_type: u32,
        into_task: u32,
        options: u32,
        at_address: &mut u64,
        of_size: &mut u64,
    ) -> Status;
    /// `IOConnectUnmapMemory64`.
    fn connect_unmap_memory_64(&self, connect: u32, memory_type: u32, from_task: u32, at_address: u64) -> Status;
}

/// An open IOKit connection to the GPU's user client.
pub struct IoKitChannel {
    io: Arc<dyn IokitCalls>,
    connect: u32,
    closed: AtomicBool,
}

impl std::fmt::Debug for IoKitChannel {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("IoKitChannel").field("connect", &self.connect).field("closed", &self.closed.load(Ordering::Relaxed)).finish()
    }
}

impl IoKitChannel {
    pub fn new(io: Arc<dyn IokitCalls>, connect: u32) -> Self {
        Self { io, connect, closed: AtomicBool::new(false) }
    }

    /// The connection's name, as the raw paths are handed it.
    pub fn connect(&self) -> u32 {
        self.connect
    }
}

impl KernelChannel for IoKitChannel {
    fn call(&self, selector: u32, data: &mut [u8]) -> Result<(), Status> {
        if self.closed.load(Ordering::Acquire) {
            return Err(k::K_IORETURN_NOT_OPEN);
        }
        // The request's structure goes in and the answer comes back in the same memory (hakios.drm.c `call`).
        let status = self.io.call_struct_method(self.connect, selector, data);
        if status != k::K_IORETURN_SUCCESS {
            return Err(status);
        }
        Ok(())
    }

    fn map_memory(&self, handle: u32) -> Result<(*mut u8, usize), Status> {
        // The client memory of the type that is the handle (BoardGPU.cpp `clientMemoryForType`).
        let mut address: u64 = 0;
        let mut bytes: u64 = 0;
        let status = self.io.connect_map_memory_64(
            self.connect,
            handle,
            self.io.task_self(),
            k::K_IO_MAP_ANYWHERE,
            &mut address,
            &mut bytes,
        );
        if status != k::K_IORETURN_SUCCESS {
            return Err(status);
        }
        Ok((address as *mut u8, bytes as usize))
    }

    fn unmap_memory(&self, handle: u32, address: *mut u8) -> Result<(), Status> {
        let status = self.io.connect_unmap_memory_64(self.connect, handle, self.io.task_self(), address as u64);
        if status != k::K_IORETURN_SUCCESS {
            return Err(status);
        }
        Ok(())
    }

    fn close(&self) {
        if !self.closed.swap(true, Ordering::AcqRel) {
            self.io.service_close(self.connect);
        }
    }
}

/// Finds the GPU's service by its name and opens its user client: the connection's name and its channel, registered
/// as the transport's connection (`translate::attach`: what the kernel answers of itself is read there, and a GPU
/// that is not ours is not used). Every refusal is [`note_error`]'s, with what was answered.
pub fn open_channel_with(io: Arc<dyn IokitCalls>) -> Result<(u32, Arc<dyn KernelChannel>), Error> {
    let name = format!("{}\0", k::GPU_SERVICE_NAME);
    // `GPU_SERVICE_NAME` is a literal of the port's own, with no NUL in it.
    let name = CStr::from_bytes_with_nul(name.as_bytes()).expect("the service's name, NUL-terminated");

    let service = io.matching_service(MAIN_PORT_DEFAULT, name);
    if service == 0 {
        note_error("IOServiceGetMatchingService", format!("no service named {} (main port {:#x})", k::GPU_SERVICE_NAME, MAIN_PORT_DEFAULT));
        return Err(Error::iokit(0, k::K_IORETURN_NOT_FOUND));
    }
    let mut connect: u32 = 0;
    let status = io.service_open(service, io.task_self(), k::GPU_OPEN_TYPE, &mut connect);
    io.object_release(service);
    if status != k::K_IORETURN_SUCCESS || connect == 0 {
        note_error(
            "IOServiceOpen",
            format!("{} (type {}): {:#x}{}", k::GPU_SERVICE_NAME, k::GPU_OPEN_TYPE, status, k::ioreturn_name(status)),
        );
        return Err(Error::iokit(0, status));
    }
    let channel: Arc<dyn KernelChannel> = Arc::new(IoKitChannel::new(io, connect));
    if let Err(e) = translate::attach(connect, channel.clone()) {
        note_error("the GPU's first answers", &e);
        channel.close();
        return Err(e);
    }
    Ok((connect, channel))
}

// ---- Apple: the framework's own functions ---------------------------------------------------------------

#[cfg(any(target_os = "ios", target_os = "macos"))]
mod real {
    use super::*;
    use core::ffi::{c_char, c_void, CStr};
    use core::ptr;

    // IOKit/IOKitLib.h and mach/mach_init.h, by their names.
    #[link(name = "IOKit", kind = "framework")]
    unsafe extern "C" {
        fn mach_task_self() -> u32;
        fn IOServiceMatching(name: *const c_char) -> *mut c_void;
        fn IOServiceGetMatchingService(port: u32, matching: *mut c_void) -> u32;
        fn IOServiceOpen(service: u32, owning_task: u32, open_type: u32, connect: *mut u32) -> Status;
        fn IOServiceClose(connect: u32) -> Status;
        fn IOObjectRelease(object: u32) -> Status;
        fn IOConnectCallStructMethod(
            connect: u32,
            selector: u32,
            input: *const u8,
            input_count: usize,
            output: *mut u8,
            output_count: *mut usize,
        ) -> Status;
        fn IOConnectMapMemory64(
            connect: u32,
            memory_type: u32,
            into_task: u32,
            at_address: *mut u64,
            of_size: *mut u64,
            options: u32,
        ) -> Status;
        fn IOConnectUnmapMemory64(connect: u32, memory_type: u32, from_task: u32, at_address: u64) -> Status;
    }

    /// IOKit's functions as they are.
    #[derive(Debug, Default, Clone, Copy)]
    pub struct RealIokit;

    // SAFETY: the functions of IOKit take whatever lock a connection needs themselves.
    unsafe impl Send for RealIokit {}
    unsafe impl Sync for RealIokit {}

    impl IokitCalls for RealIokit {
        fn task_self(&self) -> u32 {
            unsafe { mach_task_self() }
        }

        fn matching_service(&self, main_port: u32, name: &CStr) -> u32 {
            // SAFETY: `name` is NUL-terminated and alive for both calls; the dictionary IOServiceMatching makes is
            // given to IOServiceGetMatchingService, which releases it.
            unsafe {
                let matching = IOServiceMatching(name.as_ptr() as *const c_char);
                if matching.is_null() {
                    return 0;
                }
                IOServiceGetMatchingService(main_port, matching)
            }
        }

        fn service_open(&self, service: u32, owning_task: u32, open_type: u32, connect: &mut u32) -> Status {
            // SAFETY: `connect` is a valid out-pointer.
            unsafe { IOServiceOpen(service, owning_task, open_type, connect) }
        }

        fn service_close(&self, connect: u32) -> Status {
            unsafe { IOServiceClose(connect) }
        }

        fn object_release(&self, object: u32) -> Status {
            unsafe { IOObjectRelease(object) }
        }

        fn call_struct_method(&self, connect: u32, selector: u32, data: &mut [u8]) -> Status {
            let mut count = data.len();
            let (input, output, output_count) = if count == 0 {
                (ptr::null(), ptr::null_mut(), ptr::null_mut())
            } else {
                (data.as_ptr(), data.as_mut_ptr(), &mut count as *mut usize)
            };
            unsafe { IOConnectCallStructMethod(connect, selector, input, data.len(), output, output_count) }
        }

        fn connect_map_memory_64(
            &self,
            connect: u32,
            memory_type: u32,
            into_task: u32,
            options: u32,
            at_address: &mut u64,
            of_size: &mut u64,
        ) -> Status {
            unsafe { IOConnectMapMemory64(connect, memory_type, into_task, at_address, of_size, options) }
        }

        fn connect_unmap_memory_64(&self, connect: u32, memory_type: u32, from_task: u32, at_address: u64) -> Status {
            unsafe { IOConnectUnmapMemory64(connect, memory_type, from_task, at_address) }
        }
    }
}

#[cfg(any(target_os = "ios", target_os = "macos"))]
pub use real::RealIokit;

/// The GPU's channel on this Apple target, through IOKit itself.
#[cfg(any(target_os = "ios", target_os = "macos"))]
pub fn open_channel() -> Result<(u32, Arc<dyn KernelChannel>), Error> {
    open_channel_with(Arc::new(RealIokit))
}
