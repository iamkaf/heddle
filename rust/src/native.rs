use std::sync::Mutex;

use crate::Settings;

extern "C" {
    fn heddle_lzma(
        src: *const u8,
        n: usize,
        dst: *mut u8,
        size: *mut usize,
        dict: u32,
        nice: u32,
        depth: u32,
        mf: u32,
        mode: u32,
        props: u32,
    ) -> i32;
    fn heddle_decode(
        src: *const u8,
        bytes: u32,
        dst: *mut u8,
        capacity: u32,
        scratch: *mut u8,
        available: u32,
    ) -> i32;
}

pub fn compress(input: &[u8], props: u8, s: &Settings) -> Result<Vec<u8>, &'static str> {
    // Raw LZMA1 can expand incompressible data. Retry only on a short buffer.
    let mut out = vec![0; input.len() + input.len() / 16 + 64];
    loop {
        let mut size = out.len();
        // SAFETY: both slices live through the call and do not overlap.
        // Each encoder owns its state and writes at most size bytes.
        let result = unsafe {
            heddle_lzma(
                input.as_ptr(),
                input.len(),
                out.as_mut_ptr(),
                &mut size,
                s.dict_size,
                s.nice_len,
                s.depth,
                s.mf as u32,
                s.mode as u32,
                props.into(),
            )
        };
        match result {
            0 => {
                out.truncate(size);
                return Ok(out);
            }
            1 => out.resize(out.len() * 2, 0),
            _ if cfg!(feature = "liblzma") => return Err("liblzma failed"),
            _ => return Err("the LZMA encoder failed"),
        }
    }
}

pub fn verify(member: &[u8], image: &[u8], need: u32) -> Result<(), &'static str> {
    static DECODER: Mutex<()> = Mutex::new(());
    let mut decoded = vec![0; image.len().max(1)];
    let mut scratch = vec![0; need as usize];
    // SAFETY: pack checks the u32 lengths. The buffers are disjoint and
    // the mutex serializes all access to the reader's static workspace.
    let _guard = DECODER.lock().unwrap();
    let result = unsafe {
        heddle_decode(
            member.as_ptr(),
            member.len() as u32,
            decoded.as_mut_ptr(),
            image.len() as u32,
            scratch.as_mut_ptr(),
            need,
        )
    };
    if result != 0 || &decoded[..image.len()] != image {
        return Err("the member does not make the input again");
    }
    Ok(())
}
