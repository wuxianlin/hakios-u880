// SPDX-License-Identifier: MIT
//! The connections there are, by the `io_connect_t` Metal's threads name them by, and the IOSurfaces the frontend
//! told us of.
//!
//! Upstream's lock-free paths (`lib.rs` of `backend-xnu-adreno`: `call_tunnel_raw`, `wait_fence_tunnel_raw`, ...) hand
//! only a `connect` and a selector to the kernel, from several threads, without the transport object. So what a
//! connection knows -- the kernel's handle and GPU address of each buffer, how many ABI imports stand on one kernel
//! handle -- lives here, keyed by that number. The table is held for table lookups only, never across a kernel call
//! that may sleep: a wait on one thread must not hold another's `BO_ALLOC` (the reason upstream made those paths).

use std::collections::BTreeMap;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, OnceLock};

use crate::abi::{NativeAdrenoAbiDeviceInfo, NativeAdrenoAbiParams};
use crate::channel::KernelChannel;

/// A buffer as the kernel has it: its handle, the GPU address the kernel gave it, and how it was made.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct KernelBo {
    /// The kernel's GPU address of the buffer, learned at `BO_MAP` (`MSM_GEM_INFO`), the first time it is asked for.
    pub iova: Option<u64>,
    pub bytes: u64,
    /// Made by `BO_IMPORT`: the caller's memory (an IOSurface's or its own), not kernel memory.
    pub imported: bool,
    /// The IOSurface the buffer was imported by, when it was one: the note it stands on. A note lives as long as a
    /// buffer stands on it (`SurfaceKey`).
    pub surface: Option<SurfaceKey>,
    /// How many ABI buffers stand on this one kernel handle. The kernel answers the import of an IOSurface the client
    /// has already with the same handle again (BoardGPU.cpp `surfaceBuffer`: "a surface that is a buffer of this
    /// client's already is that buffer again, as with Linux's handles"), where upstream counts on one handle for each
    /// of its own imports; so the kernel's handle is closed at the last `BO_FREE` only.
    pub refs: u32,
}

/// A note's identity (`SurfaceNote`): the IOSurface it names, mapped at `base` for `bytes`. A buffer imported by a note
/// carries it, that the note is forgotten when the kernel's buffer is closed.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SurfaceKey {
    pub base: u64,
    pub bytes: u64,
    pub iosurface_id: u32,
}

#[derive(Debug, Default)]
pub struct ConnState {
    pub(crate) bos: BTreeMap<u32, KernelBo>,
    /// The id `CREATE_QUEUE` had from `MSM_SUBMITQUEUE_NEW` (0 until then).
    pub(crate) queue: u32,
}

/// What `QUERY` and `GET_DEVICE_INFO` answer, read from the kernel once when the connection is made.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct TransportConfig {
    pub params: NativeAdrenoAbiParams,
    pub device_info: NativeAdrenoAbiDeviceInfo,
    /// `MSM_PARAM_FAULTS` when the connection was made: a fault is a change from this.
    pub faults_at_open: u64,
}

/// Counters of what went over a connection, for the log of a run (`nm_v2_hakios_dump_stats`): what to look for when
/// a frame does not come out.
#[derive(Debug, Default)]
pub struct ConnStats {
    pub calls: AtomicU64,
    pub errors: AtomicU64,
    pub owned_allocs: AtomicU64,
    pub surface_imports: AtomicU64,
    pub user_imports: AtomicU64,
    /// Imports the kernel refused by a surface's ID because it has no such surface: the note was stale, its address
    /// another's by then, and the caller's memory was taken by its pages instead. Not to be seen in a run.
    pub surface_notes_stale: AtomicU64,
    /// Submits in the scoped form (the IBs and the touched imports), as upstream sends them when a pass draws into
    /// IOSurfaces: these are what make the kernel mark a surface drawn, which its display waits on.
    pub scoped_submits: AtomicU64,
    /// The kernel refused a scoped submit (`kIOReturnBadArgument`): upstream then sends plain ones for good.
    pub scoped_refused: AtomicU64,
    pub submits: AtomicU64,
    pub submits_refused: AtomicU64,
    pub waits: AtomicU64,
    /// Waits that came to their end without the fence: what Metal is told as a timeout.
    pub waits_timed_out: AtomicU64,
    /// Waits the kernel ended early because the GPU had stopped: what Metal is told as a fault.
    pub waits_faulted: AtomicU64,
}

/// One open connection: the channel to the kernel and what it knows.
pub struct Conn {
    pub(crate) channel: Arc<dyn KernelChannel>,
    pub(crate) state: Mutex<ConnState>,
    pub(crate) config: OnceLock<TransportConfig>,
    pub stats: ConnStats,
}

impl std::fmt::Debug for Conn {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Conn")
            .field("buffers", &self.state.lock().map(|s| s.bos.len()).unwrap_or(0))
            .field("config", &self.config.get())
            .finish_non_exhaustive()
    }
}

impl Conn {
    pub fn new(channel: Arc<dyn KernelChannel>) -> Self {
        Self {
            channel,
            state: Mutex::new(ConnState::default()),
            config: OnceLock::new(),
            stats: ConnStats::default(),
        }
    }

    /// The state, poisoned or not: a panic in one thread must not take the device from the others.
    #[inline]
    pub(crate) fn lock_state(&self) -> std::sync::MutexGuard<'_, ConnState> {
        self.state.lock().unwrap_or_else(|poisoned| poisoned.into_inner())
    }

    /// `QUERY`'s answer.
    pub fn params(&self) -> NativeAdrenoAbiParams {
        self.config.get().map(|c| c.params).unwrap_or_default()
    }

    /// `GET_DEVICE_INFO`'s answer.
    pub fn device_info(&self) -> NativeAdrenoAbiDeviceInfo {
        self.config.get().map(|c| c.device_info).unwrap_or_default()
    }

    pub fn config(&self) -> Option<&TransportConfig> {
        self.config.get()
    }

    /// The id of the queue `CREATE_QUEUE` made, 0 until then.
    pub fn queue_id(&self) -> u32 {
        self.lock_state().queue
    }

    /// The kernel handle and GPU address of a buffer, for a diagnostic.
    pub fn kernel_bo(&self, handle: u32) -> Option<KernelBo> {
        self.lock_state().bos.get(&handle).copied()
    }

    /// The notes this connection's buffers stand on: forgotten when the connection goes, as they are when the buffer
    /// is closed (the kernel closes the connection's buffers itself then, and no `BO_FREE` comes for them).
    pub(crate) fn surface_keys(&self) -> Vec<SurfaceKey> {
        self.lock_state().bos.values().filter_map(|bo| bo.surface).collect()
    }
}

static CONNS: OnceLock<Mutex<BTreeMap<u32, Arc<Conn>>>> = OnceLock::new();

fn conns() -> &'static Mutex<BTreeMap<u32, Arc<Conn>>> {
    CONNS.get_or_init(|| Mutex::new(BTreeMap::new()))
}

/// A connection under its `connect` (the IOKit connection's name; a number of the test's choice for a model).
pub fn insert(connect: u32, conn: Arc<Conn>) {
    conns().lock().unwrap_or_else(|p| p.into_inner()).insert(connect, conn);
}

pub fn get(connect: u32) -> Option<Arc<Conn>> {
    conns().lock().unwrap_or_else(|p| p.into_inner()).get(&connect).cloned()
}

/// Forgets the connection and closes the channel. Nothing more is called on it: whoever still holds the `Arc` only
/// looks at the table.
pub fn remove(connect: u32) -> Option<Arc<Conn>> {
    let conn = conns().lock().unwrap_or_else(|p| p.into_inner()).remove(&connect);
    if let Some(c) = &conn {
        forget_all(c.surface_keys());
        c.channel.close();
    }
    conn
}

impl Drop for Conn {
    /// Its buffers go with a connection nobody `remove`s (one that failed to be made whole): their notes too.
    fn drop(&mut self) {
        forget_all(self.surface_keys());
    }
}

/// Forgets each of `keys` (`forget_surface`).
fn forget_all(keys: Vec<SurfaceKey>) {
    if keys.is_empty() {
        return;
    }
    let mut table = surfaces().lock().unwrap_or_else(|p| p.into_inner());
    for key in keys {
        let still = table.0.get(&key.base).is_some_and(|n| n.bytes == key.bytes && n.iosurface_id == key.iosurface_id);
        if still {
            table.0.remove(&key.base);
        }
    }
}

/// The connections there are, for a diagnostic.
pub fn connections() -> Vec<(u32, Arc<Conn>)> {
    conns().lock().unwrap_or_else(|p| p.into_inner()).iter().map(|(k, v)| (*k, v.clone())).collect()
}

/// An IOSurface the frontend named: `iosurface_id` is mapped in this process from `base` for `bytes`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SurfaceNote {
    pub bytes: u64,
    pub iosurface_id: u32,
    /// The order it was noted in: the oldest note makes way when the table is full.
    seq: u64,
}

impl SurfaceNote {
    /// What identifies the note at `base`: what a buffer imported by it carries.
    #[inline]
    pub fn key(&self, base: u64) -> SurfaceKey {
        SurfaceKey { base, bytes: self.bytes, iosurface_id: self.iosurface_id }
    }
}

/// As many as hakios-drm keeps of the same thing for Turnip (`HOST_SURFACES`).
const MAX_SURFACE_NOTES: usize = 4096;

static SURFACES: OnceLock<Mutex<(BTreeMap<u64, SurfaceNote>, u64)>> = OnceLock::new();

fn surfaces() -> &'static Mutex<(BTreeMap<u64, SurfaceNote>, u64)> {
    SURFACES.get_or_init(|| Mutex::new((BTreeMap::new(), 0)))
}

/// The frontend tells of an IOSurface before it asks the kernel for the memory at its address (`BO_IMPORT`): which
/// surface is mapped there. A note at the same base replaces the one before it (an address is mapped again by another
/// surface sooner or later); when the table is full, the oldest note goes.
///
/// A note is worth what the buffer imported by it is worth: it is looked up from its base alone (`iosurface_at`), and
/// forgotten when that buffer is closed (`forget_surface`) -- an address range is other memory a little after the
/// surface that was mapped there is let go, and a note outliving it would name a surface for memory that is none.
pub fn note_iosurface(base: u64, bytes: u64, iosurface_id: u32) {
    if base == 0 || bytes == 0 || iosurface_id == 0 {
        return;
    }
    let mut table = surfaces().lock().unwrap_or_else(|p| p.into_inner());
    let seq = table.1.wrapping_add(1);
    table.1 = seq;
    table.0.insert(base, SurfaceNote { bytes, iosurface_id, seq });
    while table.0.len() > MAX_SURFACE_NOTES {
        if let Some(oldest) = table.0.iter().min_by_key(|(_, n)| n.seq).map(|(b, _)| *b) {
            table.0.remove(&oldest);
        }
    }
}

/// Forgets a surface's notes: the frontend let the surface go.
pub fn forget_iosurface(iosurface_id: u32) {
    surfaces().lock().unwrap_or_else(|p| p.into_inner()).0.retain(|_, n| n.iosurface_id != iosurface_id);
}

/// Forgets the note that is exactly `key`, if the table still holds it: the last buffer imported by it was closed, or
/// the kernel said it has no such surface. A note at the same base that is not `key` (another surface's, mapped there
/// since) is not touched.
pub fn forget_surface(key: SurfaceKey) {
    forget_all(vec![key]);
}

/// The IOSurface whose note is at `address`, if one is: an import goes by a note from the note's own base, and within
/// its bytes (the frontend names a surface at the page its memory starts at, and upstream's scanout link asks for that
/// page alone). Not by one whose note merely covers the address: the range of a surface let go is other memory a
/// little after, and the caller's buffer there is to be had by its pages. (The first system boot on NativeMetal, run
/// 947: the window server's own buffers at addresses inside a dead surface's old range were asked of the kernel as that
/// surface, fourteen times, and refused.)
pub fn iosurface_at(address: u64, bytes: u64) -> Option<SurfaceNote> {
    if address == 0 || bytes == 0 {
        return None;
    }
    let table = surfaces().lock().unwrap_or_else(|p| p.into_inner());
    let note = table.0.get(&address).copied()?;
    (bytes <= note.bytes).then_some(note)
}

#[inline]
pub(crate) fn bump(counter: &AtomicU64) {
    counter.fetch_add(1, Ordering::Relaxed);
}

/// A snapshot of a connection's counters.
pub fn stats_of(conn: &Conn) -> ConnStatsSnapshot {
    let load = |c: &AtomicU64| c.load(Ordering::Relaxed);
    ConnStatsSnapshot {
        calls: load(&conn.stats.calls),
        errors: load(&conn.stats.errors),
        owned_allocs: load(&conn.stats.owned_allocs),
        surface_imports: load(&conn.stats.surface_imports),
        user_imports: load(&conn.stats.user_imports),
        surface_notes_stale: load(&conn.stats.surface_notes_stale),
        scoped_submits: load(&conn.stats.scoped_submits),
        scoped_refused: load(&conn.stats.scoped_refused),
        submits: load(&conn.stats.submits),
        submits_refused: load(&conn.stats.submits_refused),
        waits: load(&conn.stats.waits),
        waits_timed_out: load(&conn.stats.waits_timed_out),
        waits_faulted: load(&conn.stats.waits_faulted),
        buffers: conn.lock_state().bos.len(),
    }
}

/// The counters of a connection at a moment, for the log of a run.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct ConnStatsSnapshot {
    pub calls: u64,
    pub errors: u64,
    pub owned_allocs: u64,
    pub surface_imports: u64,
    pub user_imports: u64,
    /// See [`ConnStats::surface_notes_stale`].
    pub surface_notes_stale: u64,
    pub scoped_submits: u64,
    pub scoped_refused: u64,
    pub submits: u64,
    pub submits_refused: u64,
    pub waits: u64,
    pub waits_timed_out: u64,
    pub waits_faulted: u64,
    pub buffers: usize,
}

impl std::fmt::Display for ConnStatsSnapshot {
    /// One line, as `nm_v2_hakios_dump_stats` prints it: "NativeMetal[hakios]: ..." in the process's log.
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(
            f,
            "calls {} (errors {}), buffers made {}, IOSurfaces imported {}, host imports {}, stale surface notes {}, \
             submits {} (scoped {}, refused {}) of {} asked, waits {} (timed out {}, faulted {}), live kernel buffers {}",
            self.calls,
            self.errors,
            self.owned_allocs,
            self.surface_imports,
            self.user_imports,
            self.surface_notes_stale,
            self.submits,
            self.scoped_submits,
            self.scoped_refused,
            self.submits + self.submits_refused,
            self.waits,
            self.waits_timed_out,
            self.waits_faulted,
            self.buffers
        )
    }
}

