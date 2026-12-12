use std::ops::Range;

const TRUNCATED: &str = "invalid executable headers";

fn read(data: &[u8], at: usize, width: usize) -> Result<u64, &'static str> {
    let mut bytes = [0; 8];
    bytes[..width].copy_from_slice(data.get(at..at + width).ok_or(TRUNCATED)?);
    Ok(u64::from_le_bytes(bytes))
}

fn elf(data: &[u8]) -> Result<(u64, u64), &'static str> {
    let table = read(data, 40, 8)?;
    let step = read(data, 58, 2)?;
    let count = read(data, 60, 2)?;
    let names = read(data, 62, 2)?;
    if step < 64 || names >= count || table.saturating_add(step * count) > data.len() as u64 {
        return Err("invalid ELF section table");
    }

    let sections = &data[table as usize..(table + step * count) as usize];
    let strings = (names * step) as usize;
    let start = read(sections, strings + 24, 8)?.min(data.len() as u64);
    let end = start.saturating_add(read(sections, strings + 32, 8)?);
    let strings = &data[start as usize..end.min(data.len() as u64) as usize];
    for entry in sections.chunks_exact(step as usize) {
        let name = read(entry, 0, 4)? as usize;
        if strings
            .get(name..)
            .is_some_and(|s| s.starts_with(b".text\0"))
            && read(entry, 4, 4)? == 1
            && read(entry, 8, 8)? & 4 != 0
        {
            return Ok((read(entry, 24, 8)?, read(entry, 32, 8)?));
        }
    }
    Err("missing executable .text")
}

fn pe(data: &[u8]) -> Result<(u64, u64), &'static str> {
    let offset = read(data, 60, 4)? as usize;
    let header = data.get(offset..).unwrap_or_default();
    if !header.starts_with(b"PE\0\0\x64\x86") {
        return Err("expected x86-64 PE");
    }
    let count = read(header, 6, 2)? as usize;
    let optional = read(header, 20, 2)? as usize;
    let sections = header.get(24 + optional..).unwrap_or_default();
    for entry in sections.chunks(40).take(count) {
        if entry.starts_with(b".text\0\0\0") {
            let size = read(entry, 8, 4)?.min(read(entry, 16, 4)?);
            return Ok((read(entry, 20, 4)?, size));
        }
    }
    Err("missing PE .text")
}

/// File offsets of the executable .text section in a little-endian x86-64 ELF or PE.
pub fn code_bounds(data: &[u8]) -> Result<Range<usize>, &'static str> {
    let (offset, size) = if data.starts_with(b"\x7fELF\x02\x01") && read(data, 18, 2)? == 62 {
        elf(data)?
    } else if data.starts_with(b"MZ") {
        pe(data)?
    } else {
        return Err("supply --code LO HI for a raw image");
    };
    if offset.saturating_add(size) > data.len() as u64 {
        return Err("code runs past end of file");
    }
    Ok(offset as usize..(offset + size) as usize)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pe_takes_the_smaller_of_virtual_and_stored_sizes() {
        let mut data = [0; 144];
        data[..2].copy_from_slice(b"MZ");
        data[60] = 64;
        data[64..71].copy_from_slice(b"PE\0\0\x64\x86\x01");
        data[88..93].copy_from_slice(b".text");
        data[96] = 10;
        data[104] = 16;
        data[108] = 128;
        assert_eq!(code_bounds(&data), Ok(128..138));
        data[96] = 20;
        assert_eq!(code_bounds(&data), Ok(128..144));
        assert_eq!(code_bounds(&data[..143]), Err("code runs past end of file"));
        assert_eq!(code_bounds(&data[..109]), Err(TRUNCATED));
    }

    #[test]
    fn invalid_elf_offsets() {
        let mut data = [0; 128];
        data[..6].copy_from_slice(b"\x7fELF\x02\x01");
        data[18] = 62;
        data[40] = 64;
        data[58] = 64;
        data[60] = 1;
        data[62] = 1;
        assert_eq!(code_bounds(&data), Err("invalid ELF section table"));
        data[62] = 0;
        data[88..96].fill(255);
        assert_eq!(code_bounds(&data), Err("missing executable .text"));
        data[40..48].fill(255);
        assert_eq!(code_bounds(&data), Err("invalid ELF section table"));
    }
}
