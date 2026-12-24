"""rust/parity.py's checks, with the Blood packer in the Rust one's place, then
what it leaves out: each side reads the other's members, and version 1 reads.

python3 blood/tests/parity.py [--runs N] [FILE | FILE:LO:HI ...]

Members must be byte for byte the C packer's, header and all."""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

from common import packer, root

sys.path.insert(0, str(root / "rust"))
import parity

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--runs", default=1, type=int)
parser.add_argument("inputs", nargs="*", metavar="FILE[:LO:HI]")
args = parser.parse_args()


def output(command):
    return subprocess.run(list(map(str, command)), check=True, capture_output=True).stdout


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    c = work / "heddle-c"
    subprocess.run([parity.os.environ.get("CC", "cc"), "-O2", "-DHEDDLE_CHECKED", "-D_7ZIP_ST", "pack.c", "unpack.c",
                    "unsplit.c", "lzma/LzmaEnc.c", "lzma/LzFind.c", "lzma/Bra86.c", "-o", c], cwd=root, check=True)
    ours = packer(work / "heddle-blood")
    pair = c, ours
    real = parity.compare
    crossed = [0]

    # Every member rust/parity.py compares, on the way: the C and Blood
    # packers wrote the same bytes, so read them with both.
    def compare(packers, path, out, options, best):
        member, times = real(packers, path, out, options, best)
        out.write_bytes(member)
        for binary in packers:
            back = work / "back"
            output([binary, "unpack", out, back])
            if back.read_bytes() != Path(path).read_bytes():
                raise SystemExit(f"{path} {options}: {binary.name} did not restore it")
        crossed[0] += 1
        out.unlink()
        return member, times

    parity.compare = compare
    print("The column named Rust is Blood")
    paths = list(parity.inputs(args.inputs))
    parity.benchmark(pair, paths, work / "member", args.runs, [], False)
    parity.edges(pair, work, False)
    parity.refusals(pair, work)
    print(f"{crossed[0]} members read back by both the C and the Blood reader")

    out = work / "v1"
    output([ours, "unpack", root / "tests/v1.hdl", out])
    assert out.read_bytes() == (root / "tests/v1.bin").read_bytes()
    print("tests/v1.hdl gives tests/v1.bin")

    for path, code in paths:
        for command in ("fields", "compare"):
            tail = [path, work / "f", *code] if command == "fields" else [path, *code]
            results = []
            for binary in pair:
                printed = output([binary, command, *tail])
                results.append((work / "f").read_bytes() if command == "fields" else printed)
            assert results[0] == results[1], (command, path)
    print(f"fields and compare gave the same on {len(paths)} inputs")
