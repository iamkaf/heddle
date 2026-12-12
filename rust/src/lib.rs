//! Heddle version 2 encoder for x86-64 programs. See FORMAT.md.

mod executable;
mod opcodes;
mod split;

pub use executable::code_bounds;
pub use split::{split, Fields};
