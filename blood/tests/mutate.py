"""Removes each check from the Blood reader in turn, and requires test.py's
cases to catch it: tests/mutate.py's idea and list, for the port.

python3 blood/tests/mutate.py"""
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from common import blood_dir, native

REFUSE = "{ fail Refused {} }"
MUTATIONS = {
    "first byte": ("lzma1", f"    if src.len != 0 && src[0] != 0 {REFUSE}\n", ""),
    "literal past the end": ("lzma1", f"            if out == size {REFUSE}\n", ""),
    "rep past the end": ("lzma1", "if out == 0 || out >= size {", "if out == 0 {"),
    "window": ("lzma1", " || distance >> WINDOW_BITS.to_u64() != 0", ""),
    "end marker": ("lzma1", "if distance == 0xffff_ffff && out == size", "if out == size"),
    "match past the end": ("lzma1", f"if length > size - out {REFUSE}", "if length > size - out { length = size - out }"),
    "final code": ("lzma1", "if c.code != 0 || c.at != src.len", "if c.at != src.len"),
    "extent": ("lzma1", "if c.code != 0 || c.at != src.len", "if c.code != 0 || c.at > src.len"),
    "short block": ("dictionary", f"    if src.len < 2 {REFUSE}\n", ""),
    "no rows": ("dictionary", "if count == 0 || count > MAX_ROWS", "if count > MAX_ROWS"),
    "too many rows": ("dictionary", "if count == 0 || count > MAX_ROWS", "if count == 0"),
    "rows past the block": ("dictionary", " || pos > src.len {", " {"),
    "truncated tag": ("dictionary", f"            if pos == src.len {REFUSE}\n", ""),
    "literal span": ("dictionary", " || extra > src.len - pos", ""),
    "index": ("dictionary", f"            if row >= count {REFUSE}\n", ""),
    "row length": ("dictionary", " || length > 7", ""),
    "zero length": ("dictionary", "if length == 0 || length > 7", "if length > 7"),
    "zero span": ("dictionary", "if extra == 0 || ", "if "),
    "overrun": ("dictionary", " || length > out.len - at", ""),
    "incomplete": ("dictionary", f"    if at != out.len {REFUSE}\n", ""),
    "checksum": ("member", f"    if crc ^ 0xffff_ffff != header.crc {REFUSE}\n", ""),
    "small image": ("member", "header.image > image.len || ", ""),
    "small scratch": ("member", "header.fields > scratch.len || ", ""),
    "block header": ("member", f"        if member.len - pos < 9 {REFUSE}\n", ""),
    "short dictionary block": ("member", f"            if packed < 4 {REFUSE}\n", ""),
    "fields covered": ("member", f"    if out != header.fields {REFUSE}\n", ""),
    "stream length": ("unsplit", f"        if length > fields.len - pos {REFUSE}\n", ""),
    "streams used up": ("unsplit", f"        if j.at[i] != j.end[i] {REFUSE}\n", ""),
    "stream short": ("unsplit", f"        if j.short {REFUSE}\n", ""),
}

work = Path(tempfile.mkdtemp())


def caught(item):
    """The harness's status with one check removed, or none."""
    name, change = item
    copy = work / name.replace(" ", "-") / "blood"
    copy.mkdir(parents=True)
    for part in ("reader", "cabi"):
        shutil.copytree(blood_dir / part, copy / part)
    (copy / "workspace.blood").write_text('Workspace { members: ["reader", "cabi"] }\n')
    if change:
        path = copy / "reader" / f"{change[0]}.blood"
        text = path.read_text()
        if text.count(change[1]) != 1:
            return name, None
        path.write_text(text.replace(change[1], change[2]))
    out = native(copy.parent, cwd=copy)
    with open(cases, "rb") as stream:
        r = subprocess.run([out], stdin=stream, capture_output=True, text=True)
    lines = r.stderr.strip().splitlines()
    return name, (r.returncode, lines[0][:90] if lines else "")


cases = work / "cases"
try:
    subprocess.run([sys.executable, blood_dir / "tests/reader.py", "--save", cases], check=True, capture_output=True)
    assert caught(("unchanged", None))[1][0] == 0, "the cases fail on the unchanged reader"
    bad = 0
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for name, result in pool.map(caught, MUTATIONS.items()):
            ok = result is not None and result[0] != 0
            bad += not ok
            print(f"{'caught' if ok else 'MISSED' if result else 'NOT FOUND':<9} {name}: {result and result[1]}")
finally:
    shutil.rmtree(work)
print(f"{len(MUTATIONS) - bad} of {len(MUTATIONS)} caught")
sys.exit(bad != 0)
