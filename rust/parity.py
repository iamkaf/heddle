"""Build both packers and compare complete members, including the 16-byte header.

python3 rust/parity.py --runs 5
python3 rust/parity.py --liblzma --runs 5
python3 rust/parity.py /usr/bin/ls image.bin:0x2000:0x8000

Use the six benchmark files when present, otherwise test.py's system binaries.
The default uses the bundled SDK. --liblzma uses the README table's profile.
"""
import argparse
import os
import random
import subprocess
import tempfile
from pathlib import Path
from statistics import median
from time import perf_counter

root = Path(__file__).resolve().parents[1]
corpus = root / "corpus"
readme = ["--mf", "bt4", "--nice-len", "96", "--depth", "0"]


def build(work, liblzma):
    c = work / "heddle-c"
    flags = ["-DHEDDLE_LIBLZMA", "-llzma"] if liblzma else ["-D_7ZIP_ST", "lzma/LzmaEnc.c", "lzma/LzFind.c"]
    subprocess.run([os.environ.get("CC", "cc"), "-O2", "-DHEDDLE_CHECKED", "pack.c", "unpack.c",
                    "unsplit.c", "lzma/Bra86.c", *flags, "-o", c], cwd=root, check=True)
    features = ["--features", "liblzma"] if liblzma else []
    subprocess.run(["cargo", "build", "--release", "--locked", "--offline", "--target-dir", work,
                    *features], cwd=root / "rust", check=True)
    return c, work / "release" / "heddle"


def inputs(names):
    if not names and (corpus / "core.img").exists():
        lo, hi = (corpus / "bounds").read_text().split()
        yield corpus / "core.img", ["--code", lo, hi]
        for name in ("true", "ls", "sed", "xz", "linked.exe"):
            yield corpus / name, []
        return
    for name in names or ["/usr/bin/true", "/usr/bin/ls", "/usr/bin/sed", "/usr/bin/xz"]:
        parts = name.rsplit(":", 2)
        if len(parts) == 3:
            yield Path(parts[0]), ["--code", *parts[1:]]
        else:
            yield Path(name), []


def compare(packers, path, output, options):
    members, times = [], []
    for binary in packers:
        start = perf_counter()
        subprocess.run([binary, "pack", path, output, *options], check=True)
        times.append(perf_counter() - start)
        members.append(output.read_bytes())
        output.unlink()
    a, b = members
    if a != b:
        at = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        raise SystemExit(f"{path} {options}: first difference at byte {at}, sizes {len(a)} and {len(b)}")
    return len(a), times


def benchmark(packers, paths, output, runs, profile):
    timing = f"Median of {runs} runs" if runs > 1 else "One run"
    encoder = "liblzma " + " ".join(profile) if profile else "SDK defaults"
    print(f"{timing}, {encoder}")
    print(f"{'Input':<20} {'Payload':>10} {'Member':>10} {'C (s)':>9} {'Rust (s)':>9}")
    total = 0
    times = [[0.0, 0.0] for _ in range(runs)]
    for path, code in paths:
        samples = []
        for run in times:
            size, elapsed = compare(packers, path, output, code + profile)
            samples.append(elapsed)
            run[0] += elapsed[0]
            run[1] += elapsed[1]
        total += size
        c, rust = map(median, zip(*samples))
        print(f"{path.name:<20} {size - 16:>10,} {size:>10,} {c:>9.4f} {rust:>9.4f}", flush=True)
    c, rust = map(median, zip(*times))
    print(f"{'Total':<20} {total - 16 * len(paths):>10,} {total:>10,} {c:>9.4f} {rust:>9.4f}")


def edges(packers, work):
    image, output = work / "image", work / "member"
    rng = random.Random(3801)
    count = 0

    def check(data, lo, hi, *options):
        nonlocal count
        image.write_bytes(data)
        compare(packers, image, output, ["--code", str(lo), str(hi), *options])
        count += 1

    # The raw pack inputs from test.py, including its version 1 source image.
    for n in range(64):
        data = rng.randbytes(n)
        lo = rng.randrange(n + 1)
        check(data, lo, rng.randint(lo, n))
    check(b"\x66" * 4096, 0, 4096)
    check(bytes(range(256)), 3, 250)
    check((root / "tests/v1.bin").read_bytes(), 300, 2089)

    # The two search cutoffs, counting the 84-byte fields header.
    for n in (1023, 1024, 65536, 65537):
        check(rng.randbytes(n - 84), 0, 0)
    head = rng.randbytes(1 << 16)
    far = head + rng.randbytes(3 << 15) + head
    check(far, 0, 0, "--dict-size", "0x1_0000")
    check(far, 0, 0, "--mf", "bt4", "--mode", "fast", "--depth", "0", "--nice-len", "32")
    for finder in ("hc3", "hc4", "bt2"):
        check(far, 0, 0, "--mf", finder, "--nice-len", "16")
    # Large enough to cluster the short tags. Shuffle equal-frequency
    # seven-byte forms to exercise first-appearance tie breaking.
    forms = [bytes([0x66, 0x67, 0x2e, 0x40 + (i // 64) % 16, 0x0f, 0x10 + i // 1024, 0xc0 + i % 64])
             for i in range(9000)] * 3
    rng.shuffle(forms)
    check(b"".join(forms), 0, 7 * len(forms))
    print(f"{count} additional inputs and settings matched")


def refusals(packers, work):
    image, output = work / "image", work / "member"
    image.write_bytes(bytes(100))
    output.write_bytes(b"keep")
    invalid = ("--code 0x 1", "--code 0 1 --code 0 2", "--dict-size 4095", "--dict-size 8388609",
               "--nice-len 274", "--mf bt5", "--mode ultra", "--depth 4294967296")
    for options in ("", "--code 9 8", "--code 5 101", *invalid):
        status = 2 if options in invalid else 1
        results = []
        for binary in packers:
            result = subprocess.run([binary, "pack", image, output, *options.split()], capture_output=True)
            if result.returncode != status or output.read_bytes() != b"keep":
                raise SystemExit(f"{binary} {options}: unexpected result {result}")
            results.append(result.stderr)
        if status == 1 and results[0] != results[1]:
            raise SystemExit(f"{options}: error messages differ {results}")
    print(f"{len(invalid) + 3} refusals matched")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--liblzma", action="store_true")
    parser.add_argument("--runs", default=1, type=int)
    parser.add_argument("inputs", nargs="*", metavar="FILE[:LO:HI]")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        packers = build(work, args.liblzma)
        benchmark(packers, list(inputs(args.inputs)), work / "member", args.runs, readme if args.liblzma else [])
        edges(packers, work)
        refusals(packers, work)


if __name__ == "__main__":
    main()
