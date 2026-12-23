// SPDX-License-Identifier: MIT
//! What the translation needs of a kernel connection: three calls and a close, that a model of the kernel can stand
//! in for on a build host.

use crate::Status;

/// One open connection to the GPU's user client.
///
/// `call` is one request: `selector` is the request's number (`protocol`), `data` its structure as the kernel's
/// `memcpy(&r, args->structureInput, size)` reads it and as its answer comes back in place. The answer is an IOReturn.
pub trait KernelChannel: Send + Sync {
    fn call(&self, selector: u32, data: &mut [u8]) -> Result<(), Status>;
    /// The client memory of type `handle` (a buffer of this connection), mapped anywhere in this process.
    ///
    /// The mapping stays valid until `unmap_memory` names it or `close` comes.
    fn map_memory(&self, handle: u32) -> Result<(*mut u8, usize), Status>;
    fn unmap_memory(&self, handle: u32, address: *mut u8) -> Result<(), Status>;
    /// The connection is let go (`IOServiceClose`); nothing is called on it after.
    fn close(&self) {}
}
