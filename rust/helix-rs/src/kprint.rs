//! `kprint!`/`kprintln!`: `core::fmt` output to the kernel console through `kprintf("%s", ..)`.
//! Output is chunked through a small stack buffer, so nothing is allocated.
use core::fmt::{self, Write};

use crate::ffi;

const CHUNK: usize = 96;

pub struct KWriter;

impl Write for KWriter {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        let mut buf = [0u8; CHUNK + 1];
        let mut n = 0;
        for &b in s.as_bytes() {
            // kprintf("%s") stops at a NUL, so NUL bytes are replaced rather than truncating.
            buf[n] = if b == 0 { b'?' } else { b };
            n += 1;
            if n == CHUNK {
                flush(&mut buf, n);
                n = 0;
            }
        }
        if n > 0 {
            flush(&mut buf, n);
        }
        Ok(())
    }
}

fn flush(buf: &mut [u8; CHUNK + 1], n: usize) {
    buf[n] = 0;
    // SAFETY: "%s" takes one NUL-terminated string, and `buf` is NUL-terminated at index n.
    unsafe { ffi::kprintf(b"%s\0".as_ptr(), buf.as_ptr()) };
}

#[macro_export]
macro_rules! kprint {
    ($($arg:tt)*) => {{
        use core::fmt::Write as _;
        let _ = write!($crate::kprint::KWriter, $($arg)*);
    }};
}

#[macro_export]
macro_rules! kprintln {
    ($($arg:tt)*) => {{
        $crate::kprint!($($arg)*);
        $crate::kprint!("\n");
    }};
}
