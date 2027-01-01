//! One FreeRTOS task owns all Rust futures, including transport and timers.
use core::{
    cell::RefCell,
    convert::Infallible,
    future::Future,
    pin::pin,
    task::{Context, RawWaker, RawWakerVTable, Waker},
};
use critical_section::Mutex;
use embassy_time_driver::Driver;
use embassy_time_queue_utils::Queue;

unsafe extern "C" {
    fn esp_timer_get_time() -> i64;
    fn matter_wait(micros: u32);
    fn matter_notify();
    fn matter_enter();
    fn matter_leave();
    fn matter_random(out: *mut u8, len: usize) -> bool;
    fn abort() -> !;
}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    unsafe { abort() }
}

struct CriticalSection;
critical_section::set_impl!(CriticalSection);
unsafe impl critical_section::Impl for CriticalSection {
    unsafe fn acquire() -> critical_section::RawRestoreState {
        unsafe { matter_enter() }
    }
    unsafe fn release(_: critical_section::RawRestoreState) {
        unsafe { matter_leave() }
    }
}

struct Clock(Mutex<RefCell<Queue>>);
embassy_time_driver::time_driver_impl!(static CLOCK: Clock = Clock(Mutex::new(RefCell::new(Queue::new()))));
impl Driver for Clock {
    fn now(&self) -> u64 {
        unsafe { esp_timer_get_time() as u64 }
    }
    fn schedule_wake(&self, at: u64, waker: &Waker) {
        critical_section::with(|cs| self.0.borrow_ref_mut(cs).schedule_wake(at, waker));
    }
}

// The task outlives every clone. Notifications also wake it for incoming UDP.
fn clone(_: *const ()) -> RawWaker {
    RawWaker::new(
        core::ptr::null(),
        &RawWakerVTable::new(clone, wake, wake, |_| {}),
    )
}
fn wake(_: *const ()) {
    unsafe { matter_notify() }
}

pub fn run(future: impl Future<Output = ()>) {
    let waker = unsafe { Waker::from_raw(clone(core::ptr::null())) };
    let mut context = Context::from_waker(&waker);
    let mut future = pin!(future);
    while future.as_mut().poll(&mut context).is_pending() {
        let now = CLOCK.now();
        let next = critical_section::with(|cs| CLOCK.0.borrow_ref_mut(cs).next_expiration(now));
        unsafe { matter_wait(next.saturating_sub(now).min(1_000_000) as u32) };
    }
}

pub struct Random;
impl rand_core::TryRng for Random {
    type Error = Infallible;
    fn try_next_u32(&mut self) -> Result<u32, Self::Error> {
        let mut bytes = [0; 4];
        self.try_fill_bytes(&mut bytes)?;
        Ok(u32::from_ne_bytes(bytes))
    }
    fn try_next_u64(&mut self) -> Result<u64, Self::Error> {
        let mut bytes = [0; 8];
        self.try_fill_bytes(&mut bytes)?;
        Ok(u64::from_ne_bytes(bytes))
    }
    fn try_fill_bytes(&mut self, bytes: &mut [u8]) -> Result<(), Self::Error> {
        assert!(unsafe { matter_random(bytes.as_mut_ptr(), bytes.len()) });
        Ok(())
    }
}
impl rand_core::TryCryptoRng for Random {}
