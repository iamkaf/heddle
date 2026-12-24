"""Builds of the port, for the scripts beside this one."""
import os
import subprocess
import sys
from pathlib import Path

blood_dir = Path(__file__).resolve().parents[1]
root = blood_dir.parent
blood = os.environ.get("BLOOD", str(Path.home() / ".blood/bin/blood"))


def build(entry, out, *options, cwd=blood_dir):
    r = subprocess.run([blood, "build", entry, "--release", *options, "-o", str(out)], cwd=cwd,
                       capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stdout + r.stderr)
    return Path(out)


def packer(out):
    """The heddle command."""
    return build("heddle.main", out)


def native(work, *options, cwd=blood_dir, name="native-blood"):
    """tests/native.c, the repository's own harness, on the Blood reader."""
    archive = build("heddle.cabi", work / f"{name}.a", *options, "--emit", "staticlib", cwd=cwd)
    out = work / name
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                    root / "tests/native.c", blood_dir / "cabi/heddle_h.c", archive, "-lm", "-o", out], check=True)
    return out
