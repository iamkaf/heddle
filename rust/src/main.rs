use heddle::{pack, pack_best, MatchFinder, Mode, Settings};
use std::ffi::{OsStr, OsString};
use std::{env, fs, io, process};

fn usage() -> ! {
    eprintln!(
        "usage: heddle pack [--best] INPUT OUTPUT [--code LO HI] [SETTING]
SETTING: --dict-size N (at most 8 MiB), --nice-len N, --depth N,
         --mf hc3|hc4|bt2|bt3|bt4, --mode fast|normal"
    );
    process::exit(2)
}

fn die(reason: &str) -> ! {
    eprintln!("heddle: {reason}");
    process::exit(1)
}

fn file_error(path: &OsStr, error: io::Error) -> ! {
    let message = error.to_string();
    let reason = message.split(" (os error ").next().unwrap();
    die(&format!("{}: {reason}", path.to_string_lossy()))
}

// Match pack.c's prefixes and separators, including its rejection of
// ambiguous leading zeros and of signs on unsigned values.
fn number(s: &str) -> Option<u64> {
    let (radix, digits) = match s.as_bytes() {
        [b'0', b'x' | b'X', ..] => (16, &s[2..]),
        [b'0', b'o' | b'O', ..] => (8, &s[2..]),
        [b'0', b'b' | b'B', ..] => (2, &s[2..]),
        [b'0', _, ..] => return None,
        _ => (10, s),
    };
    let mut value = None;
    for c in digits.chars() {
        if c == '_' && value.is_some() {
            continue;
        }
        let digit = u64::from(c.to_digit(radix)?);
        value = Some(
            value
                .unwrap_or(0u64)
                .checked_mul(radix.into())?
                .checked_add(digit)?,
        );
    }
    value
}

fn value(args: &mut impl Iterator<Item = OsString>) -> String {
    args.next()
        .and_then(|s| s.into_string().ok())
        .unwrap_or_else(|| usage())
}

fn integer<T: TryFrom<u64>>(args: &mut impl Iterator<Item = OsString>) -> T {
    number(&value(args))
        .and_then(|v| T::try_from(v).ok())
        .unwrap_or_else(|| usage())
}

fn main() {
    let mut args = env::args_os().skip(1);
    if args.next().as_deref() != Some(OsStr::new("pack")) {
        usage();
    }
    let mut best = false;
    let mut settings = Settings::default();
    let mut paths = Vec::new();
    let mut code = None;
    while let Some(arg) = args.next() {
        match arg.to_str() {
            Some("--best") if !best => best = true,
            Some("--code") if code.is_none() => {
                code = Some(integer::<u64>(&mut args)..integer::<u64>(&mut args));
            }
            Some("--dict-size") => settings.dict_size = integer(&mut args),
            Some("--nice-len") => settings.nice_len = integer(&mut args),
            Some("--depth") => settings.depth = integer(&mut args),
            Some("--mf") => {
                settings.mf = match value(&mut args).as_str() {
                    "hc3" => MatchFinder::Hc3,
                    "hc4" => MatchFinder::Hc4,
                    "bt2" => MatchFinder::Bt2,
                    "bt3" => MatchFinder::Bt3,
                    "bt4" => MatchFinder::Bt4,
                    _ => usage(),
                };
            }
            Some("--mode") => {
                settings.mode = match value(&mut args).as_str() {
                    "fast" => Mode::Fast,
                    "normal" => Mode::Normal,
                    _ => usage(),
                };
            }
            _ if arg.as_encoded_bytes().starts_with(b"-") && arg != "-" => usage(),
            _ => paths.push(arg),
        }
        if settings.validate().is_err() {
            usage();
        }
    }
    let [input, output] = paths.as_slice() else {
        usage()
    };
    let data = fs::read(input).unwrap_or_else(|e| file_error(input, e));
    let bounds = code.map(|range| {
        if range.start > range.end || range.end > data.len() as u64 {
            die("invalid image size or code bounds");
        }
        range.start as usize..range.end as usize
    });
    let encode = if best { pack_best } else { pack };
    let member = encode(&data, bounds, &settings).unwrap_or_else(|e| die(e));
    fs::write(output, member).unwrap_or_else(|e| file_error(output, e));
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn option_numbers() {
        assert_eq!(number("0"), Some(0));
        assert_eq!(number("0X20_00"), Some(8192));
        assert_eq!(number("0o700"), Some(448));
        assert_eq!(number("0b1_0_1"), Some(5));
        assert_eq!(number("1__2_"), Some(12));
        assert_eq!(number("18446744073709551615"), Some(u64::MAX));
        for s in [
            "",
            "+1",
            "-1",
            "01",
            "0_",
            "0x",
            "0b2",
            "0o8",
            "_1",
            "0x_1",
            "18446744073709551616",
        ] {
            assert_eq!(number(s), None, "{s}");
        }
    }
}
