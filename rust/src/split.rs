use std::ops::Range;

// In version 2 wire order. The last field after Op is the unfiltered data.
#[derive(Clone, Copy)]
enum Field {
    Sib,
    J8,
    D8,
    D8L,
    D8S,
    D32,
    D32S,
    D32L,
    Rip,
    Ish,
    I8,
    I32,
    Imr,
    I64,
    Jcc,
    Jmp,
    Call,
    Mov,
    Op,
}
use Field::*;

pub(crate) const I32_START: usize = I32 as usize;
pub(crate) const JCC: usize = Jcc as usize;
pub(crate) const OP: usize = Op as usize;
const STREAMS: usize = OP + 1;
const HEADER: usize = 4 * (STREAMS + 2);

/// Version 2 fields, with the opcode boundaries retained for dictionary encoding.
pub struct Fields {
    pub(crate) bytes: Vec<u8>,
    pub(crate) offsets: [usize; STREAMS + 2],
    pub(crate) tokens: Vec<u32>,
    // Positions of 16-bit operands among the otherwise 32-bit I32 and
    // IMR values. A dictionary may span both streams.
    narrow: [Vec<u32>; 2],
}

impl Fields {
    /// The 21 header words, the 19 streams and the unfiltered data.
    pub fn as_bytes(&self) -> &[u8] {
        &self.bytes
    }

    // Token boundaries for a joint dictionary, with I64 values split
    // in half since a row holds at most seven bytes.
    pub(crate) fn immediate_offsets(&self) -> Vec<u32> {
        let base = self.offsets[I32_START];
        let mut offsets = Vec::new();
        let mut pos = 0;
        for (i, narrow) in self.narrow.iter().enumerate() {
            let start = self.offsets[I32_START + i] - base;
            for &at in narrow {
                let at = start as u32 + at;
                offsets.extend((pos..=at).step_by(4));
                pos = at + 2;
            }
        }
        offsets.extend((pos..=(self.offsets[JCC] - base) as u32).step_by(4));
        offsets
    }

    /// Each instruction's prefixes, opcode and ModRM byte, in input order.
    pub fn forms(&self) -> impl Iterator<Item = &[u8]> {
        let ops = &self.bytes[self.offsets[OP]..self.offsets[OP + 1]];
        self.tokens
            .windows(2)
            .map(|w| &ops[w[0] as usize..w[1] as usize])
    }
}

// The same nibbles as unsplit.c. Bit 3 requests ModRM. The low three
// bits select the immediate or branch operand at the end of walk().
fn one(op: u8) -> u8 {
    match op {
        0x00..=0x3f => [8, 8, 8, 8, 1, 2, 0, 0][(op & 7) as usize],
        0x62 | 0x63 | 0x84..=0x8f | 0xc4 | 0xc5 | 0xd0..=0xd3 | 0xd8..=0xdf | 0xfe | 0xff => 8,
        0x6b | 0x80 | 0x83 | 0xc0 | 0xc1 | 0xc6 => 9,
        0x69 | 0x81 | 0xc7 => 10,
        0xf6 | 0xf7 => 15,
        0x6a | 0xa8 | 0xb0..=0xb7 | 0xcd | 0xe0..=0xe7 => 1,
        0x68 | 0xa9 => 2,
        0xb8..=0xbf => 3,
        0x70..=0x7f | 0xeb => 4,
        0xe8 => 5,
        0xe9 => 6,
        _ => 0,
    }
}

fn two(op: u8) -> u8 {
    match op {
        0x05..=0x09
        | 0x0b
        | 0x0e
        | 0x30..=0x35
        | 0x37
        | 0x77
        | 0xa0..=0xa2
        | 0xa8..=0xaa
        | 0xc8..=0xcf => 0,
        0x80..=0x8f => 6,
        0x70..=0x73 | 0xa4 | 0xac | 0xba | 0xc2 | 0xc4..=0xc6 => 9,
        _ => 8,
    }
}

// Return the stream whose last four bytes need the instruction's end address.
fn walk(mut take: impl FnMut(Field, usize) -> u8) -> Option<Field> {
    let mut width = 4;
    let mut op = loop {
        match take(Op, 1) {
            0x66 => width = 2,
            0x67 | 0xf0 | 0xf2 | 0xf3 | 0x2e | 0x3e | 0x26 | 0x64 | 0x65 | 0x36 => (),
            b => break b,
        }
    };
    let wide = matches!(op, 0x48..=0x4f);
    if op & 0xf0 == 0x40 {
        op = take(Op, 1);
    }
    let escaped = op == 0x0f;
    let kind = if escaped {
        op = take(Op, 1);
        if matches!(op, 0x38 | 0x3a) {
            take(Op, 1);
            if op == 0x3a {
                9
            } else {
                8
            }
        } else {
            two(op)
        }
    } else {
        one(op)
    };

    let mut relative = None;
    let mut modrm = 0;
    if kind & 8 != 0 {
        modrm = take(Op, 1);
        let mode = modrm >> 6;
        let rm = modrm & 7;
        let mut stack = false;
        if rm == 4 && mode != 3 {
            let base = take(Sib, 1) & 7;
            stack = base == 4;
            if base == 5 && mode == 0 {
                take(D32, 4);
            }
        } else if mode == 0 && rm == 5 {
            take(Rip, 4);
            relative = Some(Rip);
        }
        let (short, long) = if op == 0x8d {
            (D8L, D32L)
        } else if stack {
            (D8S, D32S)
        } else {
            (D8, D32)
        };
        if mode == 1 {
            take(short, 1);
        } else if mode == 2 {
            take(long, 4);
        }
    }

    match kind & 7 {
        1 => take(if op & 0xfe == 0xc0 { Ish } else { I8 }, 1),
        2 => take(if op == 0xc7 { Mov } else { I32 }, width),
        3 if wide => take(I64, 8),
        3 => take(Imr, width),
        4 => take(J8, 1),
        6 if !escaped => take(Jmp, 4),
        5 | 6 => {
            let field = if escaped { Jcc } else { Call };
            relative = Some(field);
            take(field, 4)
        }
        7 if modrm & 0x30 == 0 && op == 0xf6 => take(I8, 1),
        7 if modrm & 0x30 == 0 => take(I32, width),
        _ => 0,
    };
    relative
}

/// Split a code range at file offsets, padding a partial last instruction with zeros.
pub fn split(image: &[u8], code: Range<usize>) -> Result<Fields, &'static str> {
    let (lo, hi) = (code.start, code.end);
    if lo > hi || hi > image.len() || image.len() > 0xffffff00 {
        return Err("invalid image size or code bounds");
    }
    let mut streams: [Vec<u8>; STREAMS] = Default::default();
    let mut tokens = vec![0];
    let mut narrow: [Vec<u32>; 2] = Default::default();
    let mut pos = lo;
    while pos < hi {
        let relative = walk(|field, n| {
            let out = &mut streams[field as usize];
            if n == 2 && matches!(field, I32 | Imr) {
                narrow[field as usize - I32_START].push(out.len() as u32);
            }
            let mut byte = 0;
            for _ in 0..n {
                byte = if pos < hi { image[pos] } else { 0 };
                out.push(byte);
                pos += 1;
            }
            byte
        });
        tokens.push(streams[OP].len() as u32);
        if let Some(field) = relative {
            if pos <= hi {
                let out = &mut streams[field as usize];
                let at = out.len() - 4;
                let delta = u32::from_le_bytes(out[at..].try_into().unwrap());
                out[at..].copy_from_slice(&delta.wrapping_add(pos as u32).to_le_bytes());
            }
        }
    }

    let mut bytes = Vec::with_capacity(HEADER + image.len() + (pos - hi));
    bytes.extend((lo as u32).to_le_bytes());
    bytes.extend((hi as u32).to_le_bytes());
    for stream in &streams {
        bytes.extend((stream.len() as u32).to_le_bytes());
    }
    // The first block includes the header. Each subsequent boundary is
    // both the end of one stream and the start of the next.
    let mut offsets = [0; STREAMS + 2];
    for (i, stream) in streams.into_iter().enumerate() {
        bytes.extend(stream);
        offsets[i + 1] = bytes.len();
    }
    bytes.extend_from_slice(&image[..lo]);
    bytes.extend_from_slice(&image[hi..]);
    offsets[STREAMS + 1] = bytes.len();
    Ok(Fields {
        bytes,
        offsets,
        tokens,
        narrow,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn complete_targets_and_partial_calls() {
        let image = [9, 0xe8, 0xfa, 0xff, 0xff, 0xff, 0xe8, 1, 2, 9];
        let f = split(&image, 1..9).unwrap();
        assert_eq!(
            &f.bytes[HEADER..],
            &[0, 0, 0, 0, 1, 2, 0, 0, 0xe8, 0xe8, 9, 9]
        );
        assert_eq!(f.forms().collect::<Vec<_>>(), [&[0xe8], &[0xe8]]);
    }

    #[test]
    fn mixed_immediate_widths_follow_field_order() {
        let image = [
            0x66, 0xb8, 1, 2, // IMR, 16 bits
            0x68, 1, 2, 3, 4, // I32
            0x66, 0x68, 1, 2, // I32, 16 bits
            0x48, 0xb8, 1, 2, 3, 4, 5, 6, 7, 8, // I64
            0xb9, 1, 2, 3, 4, // IMR
        ];
        let fields = split(&image, 0..image.len()).unwrap();
        assert_eq!(fields.immediate_offsets(), [0, 4, 6, 8, 12, 16, 20]);
    }

    #[test]
    fn rip_target_includes_the_immediate() {
        let image = [0xc7, 0x05, 2, 0, 0, 0, 4, 3, 2, 1];
        let f = split(&image, 0..10).unwrap();
        assert_eq!(&f.bytes[HEADER..], &[12, 0, 0, 0, 4, 3, 2, 1, 0xc7, 0x05]);
        let f = split(&image, 0..9).unwrap();
        assert_eq!(&f.bytes[HEADER..], &[2, 0, 0, 0, 4, 3, 2, 0, 0xc7, 0x05, 1]);
    }
}
