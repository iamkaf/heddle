"""Measures the C, Rust and Blood packers side by side, on one machine.

python3 blood/bench/bench.py build DIR
python3 blood/bench/bench.py parts DIR ROUNDS FILE...
python3 blood/bench/bench.py whole DIR ROUNDS FILE...

build makes every program in DIR and prints its compiler, flags, size and
libraries. parts times the pieces each language has of its own, in process
(bench.c). whole times the commands and takes their peak memory (run.c). Both
interleave: each round runs every build once, starting one later than the last
round did, and a warm-up round comes first. Times are medians, with the 10th and 90th
percentiles in brackets. Outputs are compared on every round.

Two sets are measured. The first is each language's documented build. "same C"
rebuilds C and Rust as Blood builds: the LZMA encoder with clang -O2
-march=x86-64-v3, and Rust itself for x86-64-v3, which leaves the languages as the
only difference."""
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
from statistics import median, quantiles

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent / "tests"))
from common import build as blood_build, root

FLAGS = ["-O2", "-DHEDDLE_CHECKED", "-D_7ZIP_ST"]
C = ["unpack.c", "unsplit.c", "lzma/LzmaEnc.c", "lzma/LzFind.c", "lzma/Bra86.c"]
V3 = ["-march=x86-64-v3"]
BUILDS = ["c", "rust", "blood", "c-v3", "rust-v3"]
NAMES = dict(zip(BUILDS, ["C", "Rust", "Blood", "C, same C", "Rust, same C"]))


def shell(command, cwd=root, **env):
    print("$", *(f"{k}='{v}'" for k, v in env.items()), *command)
    subprocess.run(list(map(str, command)), cwd=cwd, check=True, env={**os.environ, **env}, capture_output=True)


def build(work):
    work.mkdir(parents=True, exist_ok=True)
    wrapper = work / "clang-v3"
    wrapper.write_text('#!/bin/sh\nexec clang -march=x86-64-v3 "$@"\n')
    wrapper.chmod(0o755)
    for name, cc in (("c", ["cc", *FLAGS]), ("c-v3", ["clang", *FLAGS, *V3])):
        shell([*cc, "pack.c", *C, "-o", work / f"heddle-{name}"])
        shell([*cc, "blood/bench/bench.c", *C, "-o", work / f"parts-{name}"])
    shell(["cc", *FLAGS, "blood/bench/stream.c", *C, "-o", work / "stream"])
    shell(["cc", "-O2", "-static", "blood/bench/run.c", "-o", work / "run"])
    for name, env in (("rust", {}), ("rust-v3", {"CC": str(wrapper), "RUSTFLAGS": "-C target-cpu=x86-64-v3"})):
        target = work / f"target-{name}"
        shell(["cargo", "build", "--release", "--locked", "--offline", "--target-dir", target], cwd=root / "rust", **env)
        shutil.copy(target / "release/heddle", work / f"heddle-{name}")
        shell(["cargo", "build", "--release", "--offline", "--target-dir", target], cwd=here / "rust", **env)
        shutil.copy(target / "release/heddle-bench", work / f"parts-{name}")
    for entry, name in (("heddle.main", "heddle-blood"), ("heddle.bench.main", "parts-blood")):
        print("$ blood build", entry, "--release")
        blood_build(entry, work / name)
    for name in BUILDS:
        stripped = work / "stripped"
        subprocess.run(["strip", "-o", stripped, work / f"heddle-{name}"], check=True)
        linked = subprocess.run(["ldd", stripped], capture_output=True, text=True).stdout.split("\n")
        libraries = [line.split()[0] for line in linked if "=>" in line]
        print(f"{NAMES[name]}: {stripped.stat().st_size:,} bytes stripped, dynamic, needs {', '.join(libraries)}")


def spread(values, unit, digits=2):
    tenths = quantiles(values, n=10, method="inclusive")
    return f"{median(values) / unit:,.{digits}f} [{tenths[0] / unit:,.{digits}f}–{tenths[8] / unit:,.{digits}f}]"


def table(title, columns, rows):
    print(f"\n{title}\n\n| Input | Part |", " | ".join(columns), "|\n|---|---|" + "---:|" * len(columns))
    for row in rows:
        print("|", " | ".join(row), "|", flush=True)


def rounds(names, count):
    for i in range(count + 1):
        k = i % len(names)
        for name in names[k:] + names[:k]:
            yield i > 0, name


def parts(work, count, files, extra):
    names = BUILDS + extra
    rows, raw = [], {}
    for path in files:
        name = Path(path).name
        lo, hi = subprocess.run([work / "stream", path, work / "stream.lzma", work / "stream.hdl"], check=True,
                                capture_output=True, text=True).stdout.split()
        size = os.path.getsize(path)
        inner = 20 if size < 1 << 18 else 3 if size < 1 << 22 else 1
        samples, made = {}, {}
        for counted, build_ in rounds(names, count):
            data = [] if build_.startswith("rust") else [work / "stream.lzma", work / "stream.hdl"]
            out = subprocess.run([work / f"parts-{build_}", path, lo, hi, *data, str(inner + 1)], check=True,
                                 capture_output=True, text=True).stdout
            for line in out.splitlines():
                part, crc, *ns = line.split()
                made.setdefault(part, set()).add(crc)
                if counted:             # each process's first pass faults its memory in
                    samples.setdefault(part, {}).setdefault(build_, []).extend(map(int, ns[1:]))
        for part, by in samples.items():
            assert len(made[part]) == 1, (name, part, made)
            rows.append([name, part] + [spread([v / 1e6 for v in by[b]], 1, 3) if b in by else "C's" for b in names])
        raw[name] = samples
    table(f"In process, milliseconds, {count} rounds", [NAMES.get(n, n) for n in names], rows)
    (work / "parts.json").write_text(json.dumps(raw))


def whole(work, count, files, extra):
    names = BUILDS + extra
    raw = {}
    for path in files:
        name = Path(path).name
        want = None
        times, peaks = {}, {}
        # Unpacking is short, so each round does it more often. The Rust command only packs.
        repeat = 3 if os.path.getsize(path) < 1 << 21 else 1
        for counted, build_ in rounds(names, count):
            for part, runs in (("pack", 1), ("unpack", repeat)):
                if part == "unpack" and build_.startswith("rust"):
                    continue
                source, target = (path, work / "member") if part == "pack" else (work / "member", work / "image")
                for _ in range(runs):
                    out = subprocess.run([work / "run", work / f"heddle-{build_}", part, source, target], check=True,
                                         capture_output=True, text=True).stdout.split()
                    if counted:
                        times.setdefault(part, {}).setdefault(build_, []).append(int(out[0]) / 1e6)
                        peaks.setdefault(part, {}).setdefault(build_, []).append(int(out[1]))
                if part == "pack":
                    member = target.read_bytes()
                    want = want or member
                    assert member == want, (name, build_)
                else:
                    assert target.read_bytes() == Path(path).read_bytes(), (name, build_)
        rows = []
        for part in times:
            rows.append([name, part + ", ms"] + [spread(times[part][b], 1) if b in times[part] else "–" for b in names])
            rows.append([name, part + " peak, MB"] + [spread(peaks[part][b], 1024, 1) if b in peaks[part] else "–" for b in names])
        table(f"{name}: member {len(want):,} bytes, {count} rounds", [NAMES.get(n, n) for n in names], rows)
        raw[name] = [times, peaks]
        (work / "whole.json").write_text(json.dumps(raw))


if __name__ == "__main__":
    verb, work = sys.argv[1], Path(sys.argv[2]).resolve()
    if verb == "build":
        build(work)
    else:
        extra = os.environ.get("EXTRA", "").split()     # more builds in DIR, such as an older Blood one
        {"parts": parts, "whole": whole}[verb](work, int(sys.argv[3]), sys.argv[4:], extra)
