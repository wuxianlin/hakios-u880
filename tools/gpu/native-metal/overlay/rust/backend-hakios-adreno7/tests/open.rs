// SPDX-License-Identifier: MIT
//! The GPU's being found and opened (`iokit::open_channel_with`), over a model of IOKit's calls and of the kernel
//! (`cargo test --features fake-kernel`). The translation above the channel is `tests/translation.rs`; these are the
//! calls below it, that the tablet made for the first time on 2026-12-23 and that were wrong.
#![cfg(feature = "fake-kernel")]

use std::sync::{Arc, Mutex};

use backend_hakios_adreno7::abi::{self as wire, AbiWirePod, NativeAdrenoAbiDeviceInfo, NativeAdrenoAbiParams};
use backend_hakios_adreno7::fake::{FakeIokit, FakeKernel, FIRST_CONNECT, SERVICE, TASK_SELF};
use backend_hakios_adreno7::iokit::{self, IokitCalls, MAIN_PORT_DEFAULT};
use backend_hakios_adreno7::protocol::{K_IORETURN_NOT_FOUND, K_IORETURN_NOT_OPEN, K_IORETURN_NOT_READY};
use backend_hakios_adreno7::{registry, transport, Error, HakiosTransport};

/// The last error is one for the whole process: the tests that read it take turns.
static TURNS: Mutex<()> = Mutex::new(());

fn model(tag: u32) -> (Arc<FakeKernel>, Arc<FakeIokit>) {
    let kernel = FakeKernel::new();
    let io = FakeIokit::new(kernel.clone(), FIRST_CONNECT + tag * 16);
    (kernel, io)
}

/// An ABI call with no request.
fn ask<R: Default + AbiWirePod>(connect: u32, m: u32) -> Result<R, backend_hakios_adreno7::Error> {
    let conn = registry::get(connect).expect("the connection is the transport's");
    let mut reply = R::default();
    let mut bytes = wire::as_bytes_mut(&mut reply).to_vec();
    backend_hakios_adreno7::translate::call(&conn, m, &[], &mut bytes)?;
    wire::as_bytes_mut(&mut reply).copy_from_slice(&bytes);
    Ok(reply)
}

/// The GPU is found by its name through IOKit's default main port, opened as type 0 for this task, and what it then
/// answers is the kernel's: the connection is the transport's.
#[test]
fn the_gpu_is_found_through_the_default_main_port_and_opened_for_this_task() {
    let _turns = TURNS.lock().unwrap_or_else(|p| p.into_inner());
    let (kernel, io) = model(1);
    kernel.set_speed_bin(7);
    let (connect, channel) = iokit::open_channel_with(io.clone()).expect("found and opened");
    assert_eq!(connect, FIRST_CONNECT + 16);
    assert_eq!(
        io.log(),
        [
            format!("IOServiceGetMatchingService(main port {MAIN_PORT_DEFAULT:#x}, \"HakiosGPU\") -> a service"),
            format!("IOServiceOpen(service {SERVICE:#x}, task {TASK_SELF:#x}, type 0) -> connect {connect:#x}"),
            format!("IOObjectRelease({SERVICE:#x})"),
        ],
        "the main port is kIOMainPortDefault, the service is let go, and nothing else was asked of IOKit at open"
    );
    // what the kernel answered of itself: the chip, with the speed bin the kernel puts above it dropped
    let info = ask::<NativeAdrenoAbiDeviceInfo>(connect, wire::method::GET_DEVICE_INFO).unwrap();
    assert_eq!(info.chip_id, 0x4303_0b00);
    let params = ask::<NativeAdrenoAbiParams>(connect, wire::method::QUERY).unwrap();
    assert_eq!(params.abi_version, wire::NATIVE_ADRENO_ABI_VERSION);
    // and the channel is the one the connection uses: the kernel's model saw the parameters asked
    assert!(kernel.calls(backend_hakios_adreno7::protocol::MSM_GET_PARAM) >= 8);
    drop(channel);
    registry::remove(connect);
}

/// The defect of 2026-12-23, as a test: the GPU was looked for through `0xffffffff` (`MACH_PORT_DEAD`, a port of
/// nobody's) where IOKit takes `kIOMainPortDefault`. As the framework finds nothing through a port that is no port,
/// the model finds nothing: the transport must ask through the default one, and does.
#[test]
fn a_main_port_that_is_no_port_finds_nothing_and_the_transport_never_asks_through_one() {
    let _turns = TURNS.lock().unwrap_or_else(|p| p.into_inner());
    let (_kernel, io) = model(2);
    let name = std::ffi::CString::new("HakiosGPU").unwrap();
    assert_eq!(io.matching_service(0xffff_ffff, &name), 0, "0xffffffff is no port: no service");
    assert_eq!(io.matching_service(1, &name), 0, "a port of nobody's in the model: no service");
    assert_eq!(io.matching_service(MAIN_PORT_DEFAULT, &name), SERVICE);
    io.clear_log();
    let _ = iokit::open_channel_with(io.clone()).expect("found and opened");
    assert!(io.log().iter().all(|line| !line.contains("main port") || line.contains(&format!("main port {MAIN_PORT_DEFAULT:#x}"))));
}

/// When there is no service, that is the error and the last error says it.
#[test]
fn no_service_is_said() {
    let _turns = TURNS.lock().unwrap_or_else(|p| p.into_inner());
    let (_kernel, io) = model(3);
    io.no_service();
    let error = iokit::open_channel_with(io.clone()).err().expect("nothing to open");
    assert_eq!(error.status(), Some(K_IORETURN_NOT_FOUND));
    assert_eq!(iokit::last_error().as_deref(), Some("IOServiceGetMatchingService: no service named HakiosGPU (main port 0x0)"));
    assert!(registry::get(FIRST_CONNECT + 3 * 16).is_none(), "no connection was made");
}

/// A refusal of `IOServiceOpen` (the kernel's `gpu_only`, a GPU not ready) is the error, with its number and name in
/// the last error; the service is let go all the same.
#[test]
fn a_refused_open_is_its_status_and_is_said() {
    let _turns = TURNS.lock().unwrap_or_else(|p| p.into_inner());
    let (_kernel, io) = model(4);
    io.refuse_open(K_IORETURN_NOT_READY);
    let error = iokit::open_channel_with(io.clone()).err().expect("nothing to open");
    assert_eq!(error.status(), Some(K_IORETURN_NOT_READY));
    assert_eq!(
        iokit::last_error().as_deref(),
        Some("IOServiceOpen: HakiosGPU (type 0): 0xe00002d8 (NotReady)")
    );
    assert_eq!(io.log().last().unwrap(), &format!("IOObjectRelease({SERVICE:#x})"), "the service is released after a refusal too");
}

/// The transport opens through the same door, and a refused ABI method leaves its trace for the frontend: the number
/// `nm_v2_device_create` answers says nothing, `nm_v2_hakios_last_error` does.
#[test]
fn the_transport_opens_the_same_way_and_a_refused_method_is_the_last_error() {
    let _turns = TURNS.lock().unwrap_or_else(|p| p.into_inner());
    let (kernel, io) = model(5);
    let transport = HakiosTransport::open_with(io.clone()).expect("found and opened");
    let connect = transport.raw_connect();
    assert_eq!(connect, FIRST_CONNECT + 5 * 16);
    // of IOKit: looked for, opened, released; the kernel's model was asked what the GPU is (the parameters, `attach`)
    assert_eq!(io.log().len(), 3);
    assert!(kernel.calls(backend_hakios_adreno7::protocol::MSM_GET_PARAM) >= 8);

    let error = transport::call_tunnel_raw(connect, 0, wire::method::NOTE, &[], &mut []).err().expect("not offered");
    assert!(matches!(error, Error::UnsupportedMethod(wire::method::NOTE)));
    let mut text = [0u8; 256];
    let n = transport::nm_v2_hakios_last_error(text.as_mut_ptr() as *mut core::ffi::c_char, text.len() as u32);
    assert_eq!(&text[..n as usize], b"ABI method 18: ABI method 18 is not offered here".as_slice());
    assert_eq!(text[n as usize], 0);
}

/// After the connection is closed, the channel says so and asks nothing more.
#[test]
fn a_closed_channel_answers_not_open_and_asks_nothing() {
    let _turns = TURNS.lock().unwrap_or_else(|p| p.into_inner());
    let (_kernel, io) = model(6);
    let (connect, channel) = iokit::open_channel_with(io.clone()).expect("found and opened");
    io.clear_log();
    channel.close();
    channel.close();
    let mut request = [0u8; 24];
    assert_eq!(channel.call(backend_hakios_adreno7::protocol::MSM_GET_PARAM, &mut request).err(), Some(K_IORETURN_NOT_OPEN));
    assert_eq!(io.log(), vec![format!("IOServiceClose({connect:#x})")], "closed once, and nothing after it reaches IOKit");
    registry::remove(connect);
}
