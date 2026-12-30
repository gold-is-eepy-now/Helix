//! The global allocator: Rust's `alloc` over the kernel heap (`kmalloc`/`kfree`).
//!
//! Allocation failure policy (project decision, docs/44-rust.md): the crate is built with
//! `--cfg no_global_oom_handling`, so the allocating APIs that cannot fail (`Vec::push`, `Box::new`,
//! `vec!`, `format!`) do not exist at all. Only fallible ones (`try_reserve`, ...) compile, so
//! running out of memory is always an `Err` the caller must handle, never a panic.
use core::alloc::{GlobalAlloc, Layout};

use crate::ffi;

/// kmalloc returns 16-byte-aligned memory (HEAP_ALIGN in heap.c).
const KMALLOC_ALIGN: usize = 16;

pub struct KernelAllocator;

unsafe impl GlobalAlloc for KernelAllocator {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        // The heap cannot honour a stricter alignment; refuse instead of returning a misaligned
        // pointer. `alloc` is allowed to return null.
        if layout.align() > KMALLOC_ALIGN {
            return core::ptr::null_mut();
        }
        ffi::kmalloc(layout.size())
    }

    unsafe fn dealloc(&self, ptr: *mut u8, _layout: Layout) {
        ffi::kfree(ptr)
    }
}

#[global_allocator]
static ALLOCATOR: KernelAllocator = KernelAllocator;

/// Allocation failed. Carries the value that could not be stored so the caller can keep it.
pub struct AllocError<T>(pub T);

/// A growable array whose every allocation can fail. Thin wrapper over `Vec` that exposes only
/// the fallible operations.
pub struct KVec<T> {
    inner: alloc::vec::Vec<T>,
}

impl<T> KVec<T> {
    pub const fn new() -> Self {
        KVec { inner: alloc::vec::Vec::new() }
    }

    pub fn try_push(&mut self, value: T) -> Result<(), AllocError<T>> {
        if self.inner.try_reserve(1).is_err() {
            return Err(AllocError(value));
        }
        // push_within_capacity only fails when there is no room, which try_reserve ruled out.
        self.inner.push_within_capacity(value).map(|_| ()).map_err(AllocError)
    }

    pub fn try_reserve(&mut self, additional: usize) -> bool {
        self.inner.try_reserve(additional).is_ok()
    }

    pub fn as_slice(&self) -> &[T] {
        &self.inner
    }

    pub fn len(&self) -> usize {
        self.inner.len()
    }
}
