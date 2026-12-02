//! Reservations live with target-specific textures, not with a wl_surface commit.
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

const WINDOW: Duration = Duration::from_millis(16);
const MIB: u64 = 1024 * 1024;
const MIN_WORK: u64 = 4096;

#[derive(Debug, Default)]
struct Usage {
    resident: u64,
    pixels: u64,
    since: Option<Instant>,
}

#[derive(Debug)]
pub(crate) struct Account {
    bytes: u64,
    work: u64,
    usage: Mutex<Usage>,
}

impl Account {
    fn new(bytes: u64, work: u64) -> Self {
        Self { bytes, work, usage: Mutex::default() }
    }

    pub(super) fn client() -> Self { Self::new(16 * MIB, MIB) }
    pub(super) fn target() -> Self { Self::new(48 * MIB, 3 * MIB) }

    fn fits(&self, u: &mut Usage, bytes: u64, work: u64, now: Instant) -> bool {
        if u.since.is_none_or(|t| now.duration_since(t) >= WINDOW) {
            u.since = Some(now);
            u.pixels = 0;
        }
        bytes <= self.bytes - u.resident && work <= self.work - u.pixels
    }
}

#[derive(Debug, Clone)]
pub(super) struct Scope {
    pub client: Arc<Account>,
    pub target: Arc<Account>,
}

impl Scope {
    pub fn same(&self, other: &Self) -> bool {
        Arc::ptr_eq(&self.client, &other.client) && Arc::ptr_eq(&self.target, &other.target)
    }

    fn charge(&self, bytes: u64, pixels: u64, now: Instant) -> bool {
        // Consistent order; a failed charge consumes neither account's balance.
        let mut t = self.target.usage.lock().unwrap();
        let mut c = self.client.usage.lock().unwrap();
        if !self.target.fits(&mut t, bytes, pixels, now) || !self.client.fits(&mut c, bytes, pixels, now) {
            return false;
        }
        t.resident += bytes;
        c.resident += bytes;
        t.pixels += pixels;
        c.pixels += pixels;
        true
    }

    pub fn work(&self, pixels: u64) -> bool { self.charge(0, pixels.max(MIN_WORK), Instant::now()) }

    pub fn reserve(&self, bytes: u64, pixels: u64) -> Option<Reservation> {
        // Tiny GL objects also carry bookkeeping and driver allocation overhead.
        let bytes = bytes.max(4096);
        self.charge(bytes, pixels.max(MIN_WORK), Instant::now())
            .then(|| Reservation { scope: self.clone(), bytes })
    }
}

#[derive(Debug)]
pub(super) struct Reservation {
    pub scope: Scope,
    bytes: u64,
}

impl Drop for Reservation {
    fn drop(&mut self) {
        self.scope.target.usage.lock().unwrap().resident -= self.bytes;
        self.scope.client.usage.lock().unwrap().resident -= self.bytes;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn independent_clients_and_targets_share_limits_until_textures_drop() {
        let account = |n: u64| Arc::new(Account::new(n * 4096, MIB));
        let a = Scope { client: account(2), target: account(3) };
        let b = Scope { client: account(2), target: a.target.clone() };
        let capture = Scope { client: a.client.clone(), target: account(3) };
        let retained = a.reserve(8192, 1).unwrap();
        assert!(capture.reserve(1, 1).is_none()); // Same client, different target.
        let other = b.reserve(4096, 1).unwrap();
        assert!(b.reserve(1, 1).is_none()); // Same target, different client.
        drop(retained);
        assert!(capture.reserve(8192, 1).is_some());
        assert!(b.reserve(4096, 1).is_some());
        drop(other);
    }

    #[test]
    fn recreating_a_surface_does_not_refund_raster_work() {
        let now = Instant::now();
        let target = Arc::new(Account::new(1, 8));
        let a = Scope { client: Arc::new(Account::new(1, 5)), target: target.clone() };
        let b = Scope { client: Arc::new(Account::new(1, 5)), target };
        assert!(a.charge(0, 5, now));
        assert!(!a.clone().charge(0, 1, now));
        assert!(b.charge(0, 3, now));
        assert!(!b.charge(0, 1, now));
        assert!(a.charge(0, 5, now + WINDOW));
    }
}
