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
    /// How many ABI buffers stand on this one kernel handle. The kernel answers the import of an IOSurface the client
    /// has already with the same handle again (BoardGPU.cpp `surfaceBuffer`: "a surface that is a buffer of this
    /// client's already is that buffer again, as with Linux's handles"), where upstream counts on one handle for each
    /// of its own imports; so the kernel's handle is closed at the last `BO_FREE` only.
    pub refs: u32,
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
        c.channel.close();
    }
    conn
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

/// As many as hakios-drm keeps of the same thing for Turnip (`HOST_SURFACES`).
const MAX_SURFACE_NOTES: usize = 4096;

static SURFACES: OnceLock<Mutex<(BTreeMap<u64, SurfaceNote>, u64)>> = OnceLock::new();

fn surfaces() -> &'static Mutex<(BTreeMap<u64, SurfaceNote>, u64)> {
    SURFACES.get_or_init(|| Mutex::new((BTreeMap::new(), 0)))
}

/// The frontend tells of an IOSurface before it asks the kernel for the memory at its address (`BO_IMPORT`): which
/// surface is mapped there. A note at the same base replaces the one before it (an address is mapped again by another
/// surface sooner or later); when the table is full, the oldest note goes. A note that is stale is harmless unless
/// the same address is asked for, and the frontend notes every surface it asks for.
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

/// Forgets a surface's note: the frontend let the surface go.
pub fn forget_iosurface(iosurface_id: u32) {
    surfaces().lock().unwrap_or_else(|p| p.into_inner()).0.retain(|_, n| n.iosurface_id != iosurface_id);
}

/// The IOSurface whose note covers `[address, address + bytes)`, if one does.
pub fn iosurface_at(address: u64, bytes: u64) -> Option<SurfaceNote> {
    if address == 0 || bytes == 0 {
        return None;
    }
    let table = surfaces().lock().unwrap_or_else(|p| p.into_inner());
    let (base, note) = table.0.range(..=address).next_back()?;
    if *base <= address && address - base <= note.bytes && bytes <= note.bytes - (address - base) {
        Some(*note)
    } else {
        None
    }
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
            "calls {} (errors {}), buffers made {}, IOSurfaces imported {}, host imports {}, \
             submits {} (scoped {}, refused {}) of {} asked, waits {} (timed out {}, faulted {}), live kernel buffers {}",
            self.calls,
            self.errors,
            self.owned_allocs,
            self.surface_imports,
            self.user_imports,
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

