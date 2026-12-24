//! The Rust side of the in-process benchmark: bench IMAGE LO HI N, as
//! bench.c, for the two parts the Rust packer has of its own. Its reader is
//! unpack.c and unsplit.c.
use std::time::Instant;

fn crc32(bytes: &[u8]) -> u32 {
    !bytes.iter().fold(!0u32, |crc, &b| {
        (0..8).fold(crc ^ u32::from(b), |c, _| (c >> 1) ^ (0xedb88320 & (0u32.wrapping_sub(c & 1))))
    })
}

fn time<T>(name: &str, runs: usize, mut make: impl FnMut() -> T, bytes: impl Fn(&T) -> &[u8]) -> T {
    let mut made = make();
    let mut ns = String::new();
    for _ in 0..runs {
        let start = Instant::now();
        let next = make();
        ns += &format!(" {}", start.elapsed().as_nanos());
        made = next;
    }
    println!("{name} {:08x}{ns}", crc32(bytes(&made)));
    made
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let image = std::fs::read(&args[1]).unwrap();
    let code = args[2].parse().unwrap()..args[3].parse().unwrap();
    let runs = args[4].parse().unwrap();
    let fields = time("split", runs, || heddle::split(&image, code.clone()).unwrap(), |f| f.as_bytes());
    time("dictionary", runs, || fields.dictionary(), |d| d);
}
