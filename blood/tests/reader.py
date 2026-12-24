"""Runs test.py as it is, and its cases on the Blood reader too.

python3 blood/tests/reader.py [--save CASES] [FILE | FILE:LO:HI ...]

test.py makes members, good and damaged, holds the Python reader to them, and
feeds them all to tests/native.c on the C reader. Here the same bytes go to the
same harness on the Blood reader as well, so all three must give each case the
same verdict and the same image, and leave the scratch clear.

Two of a reader's checks have no case in test.py: that blocks make all of the
fields, and that every stream is used up. extra() adds one each, which Python's
reader and the C one must refuse too."""
import os
import runpy
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

from common import native, root

args = sys.argv[1:]
save = None


def extra():
    import heddle
    import split

    def refused(payload, image, fields, tag):
        head = struct.pack("<4sII", tag, image, fields)
        member = head + struct.pack("<I", zlib.crc32(payload, zlib.crc32(head))) + payload
        try:
            heddle.unpack(member)
        except (ValueError, struct.error):
            return struct.pack("<4I", len(member), image, fields, 1) + member
        raise AssertionError("Python accepted a damaged member")

    image = bytes(range(256))
    fields = split.split(image, 3, 250)
    part = heddle.compress(fields[:-4])     # the image's last bytes are left out
    short = refused(struct.pack("<BII", 93, len(part), len(fields) - 4) + part, 256, len(fields), b"HDB2")
    sib, = struct.unpack_from("<I", fields, 8)
    longer = fields[:8] + struct.pack("<I", sib + 1) + fields[12:84 + sib] + b"\0" + fields[84 + sib:]
    unused = refused(heddle.compress(longer), 256, len(longer), b"HDS2")
    return short + unused


if args[:1] == ["--save"]:
    save, args = Path(args[1]).resolve(), args[2:]
real = subprocess.run
seen = []


def run(command, *rest, **options):
    result = real(command, *rest, **options)
    if options.get("input") and Path(command[0]).name == "test":
        seen.append(bytes(options["input"]))
    return result


subprocess.run = run
sys.path.insert(0, str(root))
files = [name.rsplit(":", 2) for name in args]
sys.argv = [str(root / "test.py"), *(":".join([os.path.abspath(f[0]), *f[1:]]) for f in files)]
os.chdir(root)                          # it names its C sources from there
runpy.run_path(str(root / "test.py"), run_name="__main__")
subprocess.run = real

assert len(seen) == 1, "test.py did not run its native harness once"
more = extra()
cases, count, refused, at = seen[0] + more, 0, 0, 0
while at < len(cases):
    size, image, scratch, outcome = struct.unpack_from("<4I", cases, at)
    at += 16 + size + (image if outcome == 0 else 0)
    count += 1
    refused += outcome == 1
if save:
    save.write_bytes(cases)
with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp) / "native-c"
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O1", "-DHEDDLE_CHECKED", "tests/native.c", "unpack.c",
                    "unsplit.c", "-o", c], check=True)
    subprocess.run([c], input=more, check=True)
    r = subprocess.run([native(Path(tmp))], input=cases, capture_output=True)
    if r.returncode:
        sys.exit(f"the Blood reader: status {r.returncode}: {r.stderr.decode()}")
print(f"{count} cases passed on the Blood reader: {count - refused} accepted, {refused} refused")
