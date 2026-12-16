//! Platform backend boundary (see docs/RFC/0002-lite-platforms.md).
//!
//! M4-0 extracted the X11 code that used to live in main.rs into `x11`.
//! The same free-function surface is what the macOS / Windows backends
//! (M4a/M4b) will implement.

#[cfg(target_os = "linux")]
pub mod x11;
