//! Heddle version 2 encoder for x86-64 programs. See FORMAT.md.
//!
//! [`pack`] takes a whole image and an optional range of code bytes. Pass
//! `None` to find the executable .text section in an ELF or PE file.
//!
//! ```
//! use heddle::{pack, Settings};
//!
//! let image = [0x55, 0x48, 0x89, 0xe5, 0x5d, 0xc3];
//! let member = pack(&image, Some(0..image.len()), &Settings::default())?;
//! assert_eq!(&member[..4], b"HDS2");
//! # Ok::<(), &'static str>(())
//! ```
//!
//! Build with `cargo build --release` in this directory. The default uses
//! the bundled LZMA SDK. Both builds need a C compiler and an archiver for
//! the native compression interface and the checked reader.
//!
//! ```text
//! target/release/heddle pack [--best] INPUT OUTPUT [--code LO HI]
//! python3 parity.py --best --runs 5
//! ```
//!
//! By default the result matches the C packer byte for byte. Use `--best`
//! or [`pack_best`] to spend more time searching for smaller streams.
//!
//! For the README benchmark, build with `--features liblzma` and pass
//! `--mf bt4 --depth 0 --nice-len 96` to the pack command. The comparison
//! script selects both with `python3 parity.py --liblzma --runs 5`.

mod blocks;
mod executable;
mod native;
mod opcodes;
mod split;

pub use executable::code_bounds;
pub use split::{split, Fields};

use std::ops::Range;

/// Largest LZMA dictionary the readers accept.
pub const WINDOW: u32 = 1 << 23;

// The match finder and mode values are liblzma's, as in pack.c.
#[derive(Clone, Copy, Debug)]
pub enum MatchFinder {
    Hc3 = 0x03,
    Hc4 = 0x04,
    Bt2 = 0x12,
    Bt3 = 0x13,
    Bt4 = 0x14,
}

#[derive(Clone, Copy, Debug)]
pub enum Mode {
    Fast = 1,
    Normal = 2,
}

/// Encoder effort. The stream's lc/lp/pb are chosen by the packer.
#[derive(Clone, Copy, Debug)]
pub struct Settings {
    pub dict_size: u32,
    pub nice_len: u32,
    /// Zero requests the match finder's default depth.
    pub depth: u32,
    pub mf: MatchFinder,
    pub mode: Mode,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            dict_size: WINDOW,
            nice_len: 64,
            depth: 256,
            mf: MatchFinder::Bt3,
            mode: Mode::Normal,
        }
    }
}

impl Settings {
    pub fn validate(&self) -> Result<(), &'static str> {
        if !(4096..=WINDOW).contains(&self.dict_size) {
            return Err("dictionary size must be between 4 KiB and 8 MiB");
        }
        if !(2..=273).contains(&self.nice_len) {
            return Err("nice length must be between 2 and 273");
        }
        Ok(())
    }
}

fn crc32(header: &[u8], payload: &[u8]) -> u32 {
    let table: [u32; 256] = std::array::from_fn(|i| {
        let mut c = i as u32;
        for _ in 0..8 {
            c = (c >> 1) ^ if c & 1 == 1 { 0xedb88320 } else { 0 };
        }
        c
    });
    let mut crc = !0u32;
    for &b in header.iter().chain(payload) {
        crc = (crc >> 8) ^ table[(crc as u8 ^ b) as usize];
    }
    !crc
}

/// Pack an entire image, using the executable's .text section if code is None.
/// The checked C reader must restore the original bytes before this returns.
pub fn pack(
    image: &[u8],
    code: Option<Range<usize>>,
    settings: &Settings,
) -> Result<Vec<u8>, &'static str> {
    encode(image, code, settings, false)
}

/// Search for a smaller member. Try more block boundaries, dictionaries
/// for numeric fields, and alternate opcode tables. Tune LZMA properties
/// and match settings on the cheapest path. The supplied settings are the
/// starting point, and their dictionary size remains the upper bound.
/// The result is no larger than [`pack`] and passes the same checked C reader.
pub fn pack_best(
    image: &[u8],
    code: Option<Range<usize>>,
    settings: &Settings,
) -> Result<Vec<u8>, &'static str> {
    encode(image, code, settings, true)
}

fn encode(
    image: &[u8],
    code: Option<Range<usize>>,
    settings: &Settings,
    search: bool,
) -> Result<Vec<u8>, &'static str> {
    settings.validate()?;
    let code = match code {
        Some(range) => range,
        None => code_bounds(image)?,
    };
    let fields = split(image, code)?;
    let need =
        u32::try_from(fields.bytes.len()).map_err(|_| "an image is at most 0xffffff00 bytes")?;
    let (magic, payload) = blocks::payload(&fields, image.len(), settings, search)?;
    if payload.len() > u32::MAX as usize - 16 {
        return Err("a member is at most 4 GiB - 1 bytes, the C reader's limit");
    }
    let mut member = Vec::with_capacity(16 + payload.len());
    member.extend(magic);
    member.extend((image.len() as u32).to_le_bytes());
    member.extend(need.to_le_bytes());
    member.extend(crc32(&member, &payload).to_le_bytes());
    member.extend(payload);
    native::verify(&member, image, need)?;
    Ok(member)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn empty_image_matches_c() {
        let member = pack(&[], Some(0..0), &Settings::default()).unwrap();
        assert_eq!(
            member,
            b"HDS2\0\0\0\0T\0\0\0\x6f\x5b\xe3\xbd\0\0\x6e\x81\x4d\xf3\xdf\xff\xff\x80\x02\0\0"
        );
    }

    #[test]
    fn search_keeps_the_default_as_a_candidate() {
        let fixture = include_bytes!("../../tests/v1.bin");
        let settings = Settings::default();
        for (image, code) in [(&[][..], 0..0), (&fixture[..], 300..2089)] {
            let reference = pack(image, Some(code.clone()), &settings).unwrap();
            let best = pack_best(image, Some(code.clone()), &settings).unwrap();
            assert!(best.len() <= reference.len());
            assert_eq!(best, pack_best(image, Some(code), &settings).unwrap());
        }
    }

    #[test]
    fn invalid_settings_and_bounds() {
        let bad = Settings {
            dict_size: WINDOW + 1,
            ..Settings::default()
        };
        assert!(pack(&[], Some(0..0), &bad).is_err());
        assert_eq!(
            pack(&[], Some(0..1), &Settings::default()),
            Err("invalid image size or code bounds")
        );
    }
}
