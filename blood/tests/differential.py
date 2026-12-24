"""Fuzzes the C and Blood readers side by side (differential.c).

python3 blood/tests/differential.py [CASES PER MEMBER AND SEED]

Seeds are fixed, so a run repeats. The members are of each layout: version 1's,
solid, blocks, and blocks with XORed targets and a dictionary."""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

from common import blood_dir, build, root

count = sys.argv[1] if len(sys.argv) > 1 else "20000"
cc = os.environ.get("CC", "cc")
with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    subprocess.run([cc, "-O2", "-DHEDDLE_CHECKED", "-D_7ZIP_ST", "pack.c", "unpack.c", "unsplit.c",
                    "lzma/LzmaEnc.c", "lzma/LzFind.c", "lzma/Bra86.c", "-o", work / "heddle"], cwd=root, check=True)
    archive = build("heddle.cabi", work / "reader.a", "--emit", "staticlib")
    subprocess.run([cc, "-O2", "-Wall", "-Wextra", "-DHEDDLE_CHECKED", blood_dir / "tests/differential.c",
                    root / "unpack.c", root / "unsplit.c", archive, "-lm", "-o", work / "differential"], check=True)
    members = [root / "tests/v1.hdl"]
    true = Path("/usr/bin/true").read_bytes()
    for name, image, code in (("solid", bytes(range(256)), ["--code", "3", "250"]),
                              ("true", true, []), ("part", true, ["--code", "0x2500", "0x3100"])):
        (work / "image").write_bytes(image)
        subprocess.run([work / "heddle", "pack", work / "image", work / name, *code], check=True)
        members.append(work / name)
    subprocess.run([work / "heddle", "pack", "/usr/bin/ls", work / "ls"], check=True)
    members.append(work / "ls")
    print("layouts:", *(m.read_bytes()[:4].decode() for m in members))
    runs = [subprocess.Popen([work / "differential", str(seed), count, *members], stdout=subprocess.PIPE, text=True)
            for seed in range(1, (os.cpu_count() or 1) + 1)]
    for seed, run in enumerate(runs, 1):
        said, _ = run.communicate()
        if run.returncode:
            sys.exit(f"seed {seed}: status {run.returncode}")
        print(f"seed {seed}: {said}", end="")
