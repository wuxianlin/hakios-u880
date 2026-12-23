# backend-hakios-adreno7

NativeMetal's kernel ABI (`NativeAdrenoABI v2`: the 21 methods of upstream `rust/backend-xnu-adreno/src/abi.rs`)
over the GPU user client of the hakios kernel (`HakiosGPUUserClient`, `drivers/iokit/BoardGPU.cpp`): the Alldocube
U880's Adreno 732 behind `drivers/board/adreno7.c`.

Upstream speaks to UniXNU's kernel, which carries each ABI method through one IOKit selector of an `AGXAccelerator`
connection and gives every client page tables of its own. The hakios kernel speaks Linux msm's requests, one selector
each, with one page table for every client. This crate is the translation; it is copied into the NativeMetal tree as
`rust/backend-hakios-adreno7/` beside `backend-linux-msm`, and upstream's `transport::iokit` module is made a re-export
of `transport.rs` here by the patch `0001-hakios-adreno7-transport.patch` (cargo feature `hakios-adreno7`).

- `protocol.rs`: the kernel's selectors and request structures (`#[repr(C)]`, sizes checked).
- `translate.rs`: each ABI method on the kernel, and the three decisions in its module comment (addresses, order,
  what a submission names).
- `registry.rs`: what a connection knows, by `io_connect_t` (upstream's lock-free paths name a connection by it); and
  the IOSurfaces the frontend named before an import, a note of each looked up from its base alone and living as long
  as the buffer imported by it (the first boot of the system on it, run 947, asked the kernel for a surface it no
  longer had, fourteen times, through a note that had outlived its surface).
- `channel.rs`: `KernelChannel`, the four calls the translation needs: IOKit's (`iokit.rs`, Apple targets) or a model's
  (`fake.rs`, feature `fake-kernel`).
- `iokit.rs`: the channel over IOKit, written once over `IokitCalls` -- the framework's functions on Apple
  (`RealIokit`), a model of them in a test (`FakeIokit`) -- and the GPU's being found and opened
  (`open_channel_with`: `MAIN_PORT_DEFAULT`, `kIOMainPortDefault`, is the port the GPU is looked for through). A
  refusal is remembered (`last_error`): the first tablet's device creation failed in one of these calls, and nothing
  said so (2026-12-23).
- `transport.rs`: `HakiosTransport` (upstream's `IoKitAdrenoTransport`), the raw functions of upstream's lock-free
  paths, and the C functions the frontend calls (`nm_v2_hakios_note_iosurface`, `..._forget_iosurface`,
  `..._stats_line`, `..._last_error`).

`cargo test --features fake-kernel` runs on a Linux build host: the translation against the model of the kernel
(`tests/translation.rs`), and the GPU's being found and opened against a model of IOKit's calls (`tests/open.rs`).
