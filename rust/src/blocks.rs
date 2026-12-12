use crate::native::compress;
use crate::split::{Fields, JCC, OP};
use crate::{MatchFinder, Mode, Settings};
use std::sync::Mutex;
use std::thread;

const END: usize = OP + 2;
const SOLID: u8 = 93; // lc/lp/pb = 3/0/2

// Start, stop (exclusive), lc, lp, pb. Stops are in increasing order
// so a single pass gives the cheapest path to each field boundary.
const GROUPS: &[(usize, usize, u8, u8, u8)] = &[
    (0, 1, 0, 0, 1),
    (1, 2, 3, 0, 0),
    (2, 5, 0, 0, 0),
    (5, 9, 0, 2, 2),
    (0, 9, 0, 0, 2),
    (0, 11, 0, 0, 2),
    (9, 11, 0, 0, 0),
    (0, 14, 0, 0, 2),
    (0, 14, 0, 0, 0),
    (9, 18, 1, 2, 2),
    (11, 18, 1, 2, 2),
    (11, 18, 0, 1, 2),
    (14, 18, 0, 1, 2),
    (18, 19, 3, 0, 0),
    (19, 20, 0, 1, 2),
    (19, 20, 0, 1, 1),
    (19, 20, 3, 0, 1),
    (19, 20, 3, 0, 3),
    (19, 20, 2, 0, 1),
    (0, 20, 0, 0, 0),
    (0, 20, 2, 0, 0),
];

fn xor_targets(fields: &Fields) -> Vec<u8> {
    let offsets = &fields.offsets;
    let jcc = offsets[JCC]..offsets[JCC + 1];
    if jcc.is_empty() {
        return Vec::new();
    }
    // No candidate with XOR reaches into the opcode or data streams.
    let mut bytes = fields.bytes[..offsets[OP]].to_vec();
    let mut prev = 0;
    for word in bytes[jcc].as_chunks_mut::<4>().0 {
        let target = u32::from_le_bytes(*word);
        *word = (target ^ prev).to_le_bytes();
        prev = target;
    }
    bytes
}

#[derive(Clone, Copy, PartialEq)]
enum Kind {
    Plain,
    Xor,
    Dictionary,
}

struct Job<'a> {
    start: usize,
    stop: usize,
    props: u8,
    kind: Kind,
    input: &'a [u8],
    settings: Settings,
    packed: Vec<u8>,
}

impl Job<'_> {
    fn packed_len(&self) -> u64 {
        self.packed.len() as u64 + if self.kind == Kind::Dictionary { 4 } else { 0 }
    }
}

fn run(jobs: &mut [Job]) -> Result<(), &'static str> {
    // Start large streams first. Only the work queue is reordered, so
    // thread scheduling cannot change how ties are broken.
    let mut queue: Vec<_> = jobs.iter_mut().filter(|j| !j.input.is_empty()).collect();
    queue.sort_unstable_by_key(|job| job.input.len());
    let workers = thread::available_parallelism()
        .map_or(1, usize::from)
        .min(8)
        .min(queue.len());
    let queue = Mutex::new(queue);
    thread::scope(|scope| {
        let mut handles = Vec::new();
        for _ in 0..workers {
            let handle = thread::Builder::new()
                .spawn_scoped(scope, || loop {
                    let next = queue.lock().unwrap().pop();
                    let Some(job) = next else { return Ok(()) };
                    job.packed = compress(job.input, job.props, &job.settings)?;
                })
                .map_err(|_| "cannot start a thread")?;
            handles.push(handle);
        }
        for handle in handles {
            handle.join().unwrap()?;
        }
        Ok(())
    })
}

// Spend the extra encodes only on streams in the cheapest path. First
// choose literal and position contexts, then tune the match finder for
// those contexts. Solid and dictionary properties are fixed by the reader.
fn tune(jobs: &mut [Job], path: &[usize]) -> Result<(), &'static str> {
    use MatchFinder::*;
    for contexts in [true, false] {
        let mut trials = Vec::new();
        let mut owners = Vec::new();
        for &i in path {
            let job = &jobs[i];
            let mut settings = job.settings;
            settings.dict_size = settings.dict_size.min(job.input.len().max(4096) as u32);
            let mut add = |props, settings| {
                trials.push(Job {
                    props,
                    settings,
                    packed: Vec::new(),
                    ..*job
                });
                owners.push(i);
            };
            if contexts {
                if i == 0 || job.kind == Kind::Dictionary {
                    continue;
                }
                for (lc, lp, pb) in [
                    (0, 0, 0),
                    (1, 0, 0),
                    (2, 0, 0),
                    (3, 0, 0),
                    (0, 0, 1),
                    (0, 0, 2),
                    (2, 0, 2),
                    (3, 0, 1),
                    (0, 1, 1),
                    (0, 1, 2),
                    (0, 2, 1),
                    (0, 2, 2),
                    (1, 2, 2),
                    (2, 1, 2),
                ] {
                    let props = (pb * 5 + lp) * 9 + lc;
                    if props != job.props {
                        add(props, settings);
                    }
                }
            } else {
                for (mf, nice_len, depth) in [
                    (Bt3, 64, 256),
                    (Bt4, 32, 0),
                    (Bt4, 96, 0),
                    (Bt4, 128, 256),
                    (Hc4, 64, 256),
                ] {
                    add(
                        job.props,
                        Settings {
                            mf,
                            nice_len,
                            depth,
                            mode: Mode::Normal,
                            ..settings
                        },
                    );
                }
                if settings.dict_size > 4096 {
                    settings.dict_size = (settings.dict_size / 2).max(4096);
                    add(job.props, settings);
                }
            }
        }
        run(&mut trials)?;
        for (trial, i) in trials.into_iter().zip(owners) {
            if trial.packed.len() < jobs[i].packed.len() {
                jobs[i] = trial;
            }
        }
    }
    Ok(())
}

type Payload = (&'static [u8; 4], Vec<u8>);

pub fn payload(
    fields: &Fields,
    size: usize,
    settings: &Settings,
    search: bool,
) -> Result<Payload, &'static str> {
    if fields.bytes.len() < 1024 {
        return Ok((b"HDS2", compress(&fields.bytes, SOLID, settings)?));
    }
    let offsets = &fields.offsets;
    let xored = xor_targets(fields);
    let dict = fields.dictionary();
    let mut jobs = vec![Job {
        start: 0,
        stop: END,
        props: SOLID,
        kind: Kind::Plain,
        input: &fields.bytes,
        settings: *settings,
        packed: Vec::new(),
    }];
    for &(start, stop, lc, lp, pb) in GROUPS {
        if start == 0 && stop == END && fields.bytes.len() > 65536 {
            continue;
        }
        let range = offsets[start]..offsets[stop];
        let mut add = |kind, input| {
            jobs.push(Job {
                start,
                stop,
                props: (pb * 5 + lp) * 9 + lc,
                kind,
                input,
                settings: *settings,
                packed: Vec::new(),
            })
        };
        add(Kind::Plain, &fields.bytes[range.clone()]);
        if !xored.is_empty() && start <= JCC && JCC < stop && stop <= OP {
            add(Kind::Xor, &xored[range]);
        } else if start == OP && !dict.is_empty() && dict.len() <= size {
            add(Kind::Dictionary, &dict);
        }
    }
    run(&mut jobs)?;

    // Include the nine-byte header except on empty ranges. Equal costs
    // keep the first candidate even when a later one finished sooner.
    let mut cost = [u64::MAX; END + 1];
    let mut best = [None; END + 1];
    cost[0] = 0;
    for (i, job) in jobs.iter().enumerate().skip(1) {
        if cost[job.start] == u64::MAX || job.packed_len() > u32::MAX as u64 {
            continue;
        }
        let bytes = cost[job.start]
            + if job.input.is_empty() {
                0
            } else {
                9 + job.packed_len()
            };
        if bytes < cost[job.stop] {
            cost[job.stop] = bytes;
            best[job.stop] = Some(i);
        }
    }
    if cost[END] >= jobs[0].packed.len() as u64 {
        if search {
            tune(&mut jobs, &[0])?;
        }
        return Ok((b"HDS2", std::mem::take(&mut jobs[0].packed)));
    }

    let mut path = Vec::new();
    let mut end = END;
    while let Some(i) = best[end] {
        let job = &jobs[i];
        if !job.input.is_empty() {
            path.push(i);
        }
        end = job.start;
    }
    if search {
        tune(&mut jobs, &path)?;
    }
    let mut magic = b"HDB2";
    let mut blocks = Vec::with_capacity(cost[END] as usize);
    for i in path.into_iter().rev() {
        let job = &jobs[i];
        if job.kind == Kind::Xor {
            magic = b"HDX2";
        }
        let dict = job.kind == Kind::Dictionary;
        blocks.push(if dict { 253 } else { job.props });
        blocks.extend((job.packed_len() as u32).to_le_bytes());
        blocks.extend(((offsets[job.stop] - offsets[job.start]) as u32).to_le_bytes());
        if dict {
            blocks.extend((job.input.len() as u32).to_le_bytes());
        }
        blocks.extend_from_slice(&job.packed);
    }
    Ok((magic, blocks))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{pack, split};

    #[test]
    fn xor_uses_previous_unmodified_target() {
        let mut data = Vec::new();
        for i in 0..12i32 {
            data.extend([0x0f, 0x84]);
            data.extend((7 * i - 20).to_le_bytes());
            data.push(0x90);
        }
        let fields = split(&data, 0..data.len()).unwrap();
        let xored = xor_targets(&fields);
        let mut prev = 0;
        for i in 0..12usize {
            let target = (14 * i as i32 - 14) as u32;
            let start = fields.offsets[JCC] + 4 * i;
            assert_eq!(xored[start..start + 4], (prev ^ target).to_le_bytes());
            prev = target;
        }
    }

    #[test]
    fn all_streams_and_a_partial_call() {
        // test.py's v1 fixture repacked as a version 2 member by pack.c.
        let image = include_bytes!("../../tests/v1.bin");
        let member = pack(image, Some(300..2089), &Settings::default()).unwrap();
        assert_eq!(&member[..4], b"HDB2");
        assert_eq!(&member[12..16], &[0x7d, 0x61, 0x47, 0x5b]);
    }
}
