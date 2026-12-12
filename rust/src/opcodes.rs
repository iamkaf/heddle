//! Opcode dictionary selection and encoding, in the order used by pack.c.

use crate::split::{Fields, OP};
use std::cmp::Reverse;
use std::collections::HashMap;

const MAX_ROWS: usize = 255 * 255;

struct Form<'a> {
    bytes: &'a [u8],
    count: u32,
    predecessor: Option<usize>,
    matches: u32,
    row: Option<usize>,
}

// IDs follow first appearance, the tie breaker for equally common forms.
// Longer forms have no ID in the table and always need literal spans.
fn index<'a>(ops: &'a [u8], offsets: &[u32]) -> (Vec<Form<'a>>, Vec<usize>) {
    let mut forms = Vec::new();
    let mut ids = Vec::with_capacity(offsets.len() - 1);
    let mut seen = HashMap::new();
    for pair in offsets.windows(2) {
        let bytes = &ops[pair[0] as usize..pair[1] as usize];
        if bytes.len() > 7 {
            ids.push(usize::MAX);
            continue;
        }
        let prev = ids.last().copied();
        let id = *seen.entry(bytes).or_insert_with(|| {
            forms.push(Form {
                bytes,
                count: 0,
                predecessor: prev,
                matches: 0,
                row: None,
            });
            forms.len() - 1
        });
        let f = &mut forms[id];
        f.count += 1;
        if prev.is_some() && prev == f.predecessor {
            f.matches += 1;
        }
        ids.push(id);
    }
    (forms, ids)
}

// Only count the predecessor seen on the first occurrence. A chain of
// common pairs may share a tag until it would exceed seven bytes.
fn combine(offsets: &[u32], forms: &[Form], ids: &[usize]) -> Vec<u32> {
    let mut kept = vec![0];
    for i in 1..ids.len() {
        if let Some(f) = forms.get(ids[i]) {
            if f.matches >= 16
                && f.matches >= f.count - f.count / 4
                && f.predecessor == Some(ids[i - 1])
                && offsets[i + 1] - kept[kept.len() - 1] <= 7
            {
                continue;
            }
        }
        kept.push(offsets[i]);
    }
    kept.push(offsets[ids.len()]);
    kept
}

fn tag(row: usize, short: usize) -> (u8, Option<u8>) {
    if row < short {
        return ((row + 1) as u8, None);
    }
    let page = (row - short) % (255 - short);
    let offset = (row - short) / (255 - short);
    ((short + 1 + page) as u8, Some(offset as u8))
}

fn assign(forms: &mut [Form], rank: &[usize]) {
    for (row, &id) in rank.iter().enumerate() {
        forms[id].row = Some(row);
    }
}

// With lc=3, the top three bits of the last byte select the next
// literal model. Move short tags with similar followers into one model.
// A long tag's last byte contributes to its model but never moves.
fn cluster(forms: &[Form], ids: &[usize], rank: &mut [usize]) {
    let short = rank.len();
    let mut follows = vec![[0u32; 256]; 256 + 8];
    let mut prev = 0;
    for &id in ids {
        let Some(row) = forms.get(id).and_then(|f| f.row) else {
            prev = 0;
            continue;
        };
        let (first, tail) = tag(row, short);
        if prev != 0 {
            follows[prev][first as usize] += 1;
        }
        prev = tail.map_or(first as usize, |b| 256 + (b as usize >> 5));
    }

    // Short tags start at 1. Keep slot 0 empty so chunks of 32 are models.
    let mut order: Vec<_> = (0..=short).collect();
    for _ in 0..12 {
        let mut cost = [[0i64; 256]; 8];
        for (group, tags) in order.chunks(32).enumerate() {
            let mut hist = follows[256 + group].map(|n| 1 + u64::from(n));
            for &t in tags {
                for (n, &count) in hist.iter_mut().zip(&follows[t]) {
                    *n += u64::from(count);
                }
            }
            let total = hist.iter().sum::<u64>();
            let price = hist.map(|n| i64::from(total.ilog2() - n.ilog2()));
            for (t, row) in follows.iter().enumerate().take(short + 1) {
                cost[group][t] = row.iter().zip(&price).map(|(&n, p)| i64::from(n) * p).sum();
            }
        }
        // Prices stay fixed during a pass. Strict improvement preserves
        // the first choice in a tie, including the choice to stay put.
        let mut changed = false;
        for i in 1..=short {
            let a = i >> 5;
            let x = order[i];
            let mut best = i;
            let mut gain = 0;
            for (j, &y) in order.iter().enumerate().skip(1) {
                let b = j >> 5;
                let saved = cost[a][x] + cost[b][y] - cost[a][y] - cost[b][x];
                if saved > gain {
                    best = j;
                    gain = saved;
                }
            }
            if best != i {
                order.swap(i, best);
                changed = true;
            }
        }
        if !changed {
            break;
        }
    }

    // Recover the original length/byte order within each model.
    for tags in order.chunks_mut(32) {
        tags.sort_unstable();
    }
    let original = rank.to_vec();
    for (id, &t) in rank.iter_mut().zip(&order[1..]) {
        *id = original[t - 1];
    }
}

fn literals(out: &mut Vec<u8>, span: &[u8]) {
    for chunk in span.chunks(255) {
        out.extend([0, chunk.len() as u8]);
        out.extend_from_slice(chunk);
    }
}

#[derive(PartialEq)]
enum Layout {
    Standard,
    Aligned,
    AlignedPairs,
}

fn encode(ops: &[u8], offsets: &[u32], layout: Layout) -> Vec<u8> {
    let (mut forms, mut ids) = index(ops, offsets);
    let combined;
    let mut offsets = offsets;
    if forms.len() > 32 * 255 || layout == Layout::AlignedPairs {
        combined = combine(offsets, &forms, &ids);
        if combined.len() < offsets.len() {
            offsets = &combined;
            (forms, ids) = index(ops, offsets);
        } else if layout == Layout::AlignedPairs {
            return Vec::new();
        }
    }
    if !forms.iter().any(|f| f.count > 1) {
        return Vec::new();
    }

    let mut rank: Vec<_> = (0..forms.len()).collect();
    rank.sort_unstable_by_key(|&i| (Reverse(forms[i].count), i));
    rank.truncate(MAX_ROWS);
    // Pad large tables so the long-tag prefixes occupy complete models.
    let rows = rank.len();
    let pages = (rows - 1) / 255;
    let aligned = pages.next_multiple_of(32) * 255 + 1;
    let total =
        if (layout != Layout::Standard || pages > 32) && rows < aligned && aligned <= MAX_ROWS {
            aligned
        } else {
            rows
        };
    let short = 255 - (total - 1) / 255;
    let short_rows = short.min(rows);
    let frequent = rank
        .partition_point(|&i| forms[i].count >= 24)
        .max(short_rows);
    let by_length = |&i: &usize| (forms[i].bytes.len(), forms[i].bytes);
    rank[..short_rows].sort_unstable_by_key(by_length);
    rank[short_rows..frequent].sort_unstable_by_key(by_length);
    rank[frequent..].sort_unstable_by_key(by_length);
    assign(&mut forms, &rank);
    if short >= 32 && 255 - short >= 32 {
        cluster(&forms, &ids, &mut rank[..short]);
        assign(&mut forms, &rank[..short]);
    }

    emit(ops, offsets, &forms, &ids, &rank, total)
}

// A dictionary block can expand to any contiguous part of the fields.
// Numeric order makes successive column deltas small. Also try reserving
// the one-byte tags for common values, sorting each band independently.
pub(crate) fn words(bytes: &[u8], width: usize, limit: usize) -> Vec<Vec<u8>> {
    if bytes.len() < 256 || bytes.len() / width > MAX_ROWS * 4 {
        return Vec::new();
    }
    let mut offsets: Vec<_> = (0..bytes.len() as u32).step_by(width).collect();
    offsets.push(bytes.len() as u32);
    numeric_tables(bytes, &offsets, limit)
}

pub(crate) fn numeric_tables(bytes: &[u8], offsets: &[u32], limit: usize) -> Vec<Vec<u8>> {
    let (mut forms, ids) = index(bytes, offsets);
    let rows = forms.len();
    if rows > MAX_ROWS || rows == ids.len() {
        return Vec::new();
    }
    let mut tables = Vec::new();
    let pages = (rows - 1) / 255;
    let mut layouts = vec![(rows, 0)];
    if pages > 0 {
        layouts.push((rows, 255 - pages));
        // Give long-tag prefixes their own literal context.
        if pages < 32 {
            layouts.push((32 * 255 + 1, 255 - 32));
        }
    }
    for (total, frequent) in layouts {
        if 2 + 8 * total + ids.len() > limit {
            continue;
        }
        let mut rank: Vec<_> = (0..rows).collect();
        if frequent > 0 {
            rank.select_nth_unstable_by_key(frequent, |&i| (Reverse(forms[i].count), i));
        }
        // Group by width first so 16-bit overrides do not interrupt
        // the runs of equal high bytes in a column of 32-bit values.
        let numeric = |&i: &usize, &j: &usize| {
            let (a, b) = (forms[i].bytes, forms[j].bytes);
            a.len()
                .cmp(&b.len())
                .then_with(|| a.iter().rev().cmp(b.iter().rev()))
        };
        rank[..frequent].sort_unstable_by(numeric);
        rank[frequent..].sort_unstable_by(numeric);
        assign(&mut forms, &rank);
        let encoded = emit(bytes, offsets, &forms, &ids, &rank, total);
        if encoded.len() <= limit {
            tables.push(encoded);
        }
    }
    tables
}

fn emit(
    ops: &[u8],
    offsets: &[u32],
    forms: &[Form],
    ids: &[usize],
    rank: &[usize],
    total: usize,
) -> Vec<u8> {
    let rows = rank.len();
    let short = 255 - (total - 1) / 255;
    let mut out = Vec::with_capacity(2 + total * 8 + ids.len());
    out.extend((total as u16).to_le_bytes());
    for lane in 0..8 {
        let mut before = 0;
        for &id in rank {
            let bytes = forms[id].bytes;
            let b = if lane == 0 {
                bytes.len() as u8
            } else {
                bytes.get(lane - 1).copied().unwrap_or(0)
            };
            out.push(b.wrapping_sub(before));
            before = b;
        }
        out.resize(out.len() + total - rows, 0);
    }

    let mut pending = 0;
    for (i, id) in ids.iter().copied().enumerate() {
        if let Some(row) = forms.get(id).and_then(|f| f.row) {
            literals(&mut out, &ops[pending..offsets[i] as usize]);
            let (first, tail) = tag(row, short);
            out.push(first);
            out.extend(tail);
            pending = offsets[i + 1] as usize;
        }
    }
    literals(&mut out, &ops[pending..]);
    out
}

impl Fields {
    // In a smaller dictionary, rounding the long-tag prefixes up to
    // one complete context can pay for the extra zero deltas. Try it
    // both with and without combining common instruction pairs.
    pub(crate) fn aligned_dictionaries(&self, original: &[u8], limit: usize) -> Vec<Vec<u8>> {
        if original.is_empty() || limit < 2 + 8 * (32 * 255 + 1) {
            return Vec::new();
        }
        let rows = u16::from_le_bytes([original[0], original[1]]);
        if !(256..=32 * 255).contains(&rows) {
            return Vec::new();
        }
        let ops = &self.bytes[self.offsets[OP]..self.offsets[OP + 1]];
        [Layout::Aligned, Layout::AlignedPairs]
            .into_iter()
            .map(|layout| encode(ops, &self.tokens, layout))
            .filter(|table| !table.is_empty() && table.len() <= limit)
            .collect()
    }

    /// The uncompressed dictionary block, empty if no eligible form repeats.
    pub fn dictionary(&self) -> Vec<u8> {
        encode(
            &self.bytes[self.offsets[OP]..self.offsets[OP + 1]],
            &self.tokens,
            Layout::Standard,
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn no_repeat_or_no_eligible_form() {
        assert!(encode(&[], &[0], Layout::Standard).is_empty());
        assert!(encode(&[1, 2], &[0, 1, 2], Layout::Standard).is_empty());
        assert!(encode(&[0; 16], &[0, 8, 16], Layout::Standard).is_empty());
    }

    #[test]
    fn literal_spans_cross_form_boundaries() {
        let mut ops = vec![0x90; 302];
        ops[1..301].fill(0x66);
        let encoded = encode(&ops, &[0, 1, 201, 301, 302], Layout::Standard);
        assert_eq!(
            &encoded[..13],
            &[1, 0, 1, 0x90, 0, 0, 0, 0, 0, 0, 1, 0, 255]
        );
        assert_eq!(&encoded[268..270], &[0, 45]);
        assert_eq!(encoded[315], 1);
    }

    #[test]
    fn common_pairs_stop_at_seven_bytes() {
        let mut ops = Vec::new();
        let mut offsets = vec![0];
        for b in (0x50..0x58)
            .cycle()
            .take(120 * 8)
            .chain([0x90, 0x51].repeat(20))
        {
            ops.push(b);
            offsets.push(ops.len() as u32);
        }
        for i in 0..9000u16 {
            ops.extend(i.to_le_bytes());
            offsets.push(ops.len() as u32);
        }
        let table = encode(&ops, &offsets, Layout::Standard);
        let rows = u16::from_le_bytes([table[0], table[1]]) as usize;
        assert_eq!(rows, 64 * 255 + 1);
        // Four short tags for the chain, its last byte, NOP and the
        // unpaired form. 187 other forms still get a short tag.
        assert_eq!(
            table.len(),
            2 + 8 * rows + 2 * 120 + 2 * 20 + 2 * 9000 - 187
        );
    }

    #[test]
    fn only_the_search_pads_small_opcode_tables() {
        let ops: Vec<_> = (0..256u16)
            .cycle()
            .take(512)
            .flat_map(u16::to_le_bytes)
            .collect();
        let offsets: Vec<_> = (0..=1024).step_by(2).collect();
        let rows = |layout| {
            let table = encode(&ops, &offsets, layout);
            u16::from_le_bytes([table[0], table[1]])
        };
        assert_eq!(rows(Layout::Standard), 256);
        assert_eq!(rows(Layout::Aligned), 32 * 255 + 1);
        assert!(encode(&ops, &offsets, Layout::AlignedPairs).is_empty());
    }

    #[test]
    fn word_dictionaries_respect_the_intermediate_size_limit() {
        let mut bytes: Vec<_> = (0..300u32)
            .cycle()
            .take(1200)
            .flat_map(u32::to_le_bytes)
            .collect();
        bytes.extend([1, 2]); // a final 16-bit immediate
        let tables = words(&bytes, 4, usize::MAX);
        assert_eq!(tables.len(), 3);
        let min = tables.iter().map(Vec::len).min().unwrap();
        assert!(words(&bytes, 4, min - 1).is_empty());
        assert!(words(&bytes, 4, min).iter().any(|t| t.len() == min));
    }

    #[test]
    fn long_tags_are_interleaved() {
        assert_eq!(tag(251, 252), (252, None));
        assert_eq!(tag(252, 252), (253, Some(0)));
        assert_eq!(tag(255, 252), (253, Some(1)));
        assert_eq!(tag(65024, 1), (255, Some(255)));
    }
}
