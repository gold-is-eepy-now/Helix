//! `IrqLock<T>`: Rust access to the kernel's one-CPU lock (kernel/src/irqlock.h).
//!
//! Helix runs on one CPU, so masking interrupts makes a section atomic: nothing else, not even the
//! timer's thread switch, can run until the guard is dropped. This is NOT a spinlock and is not
//! safe on SMP (SMP is out of scope for now). Rules, as in C: keep sections short, never block or
//! yield while holding the guard, and nest freely (the guard restores the flags it saw).
use core::cell::UnsafeCell;
use core::marker::PhantomData;
use core::ops::{Deref, DerefMut};

use crate::ffi;

pub struct IrqLock<T> {
    data: UnsafeCell<T>,
}

// SAFETY: on a single CPU the interrupt-off section gives exclusive access to `data` for as long
// as the guard lives. This is the property SMP would break, so it must be revisited then.
unsafe impl<T: Send> Sync for IrqLock<T> {}

impl<T> IrqLock<T> {
    pub const fn new(value: T) -> Self {
        IrqLock { data: UnsafeCell::new(value) }
    }

    pub fn lock(&self) -> IrqGuard<'_, T> {
        // SAFETY: plain C function; it only reads and clears the interrupt flag.
        let flags = unsafe { ffi::helix_irq_save() };
        IrqGuard { lock: self, flags, _not_send: PhantomData }
    }
}

pub struct IrqGuard<'a, T> {
    lock: &'a IrqLock<T>,
    flags: u64,
    // The saved flags belong to this CPU context; the guard must not move to another thread.
    _not_send: PhantomData<*mut ()>,
}

impl<T> Deref for IrqGuard<'_, T> {
    type Target = T;
    fn deref(&self) -> &T {
        // SAFETY: interrupts are off, so nothing else can be using `data`.
        unsafe { &*self.lock.data.get() }
    }
}

impl<T> DerefMut for IrqGuard<'_, T> {
    fn deref_mut(&mut self) -> &mut T {
        // SAFETY: as above, and `&mut self` makes this the only reference through this guard.
        unsafe { &mut *self.lock.data.get() }
    }
}

impl<T> Drop for IrqGuard<'_, T> {
    fn drop(&mut self) {
        // SAFETY: restores exactly the flags saved by the matching `lock`.
        unsafe { ffi::helix_irq_restore(self.flags) }
    }
}
