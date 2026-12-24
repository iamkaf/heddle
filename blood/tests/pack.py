"""Runs tests/pack.py, which holds a packer to the Python one, on the Blood
packer in place of the sanitized pack.c.

python3 blood/tests/pack.py [FILE | FILE:LO:HI ...]

Only the build is replaced: every check in tests/pack.py runs as it is. Its
liblzma build has no Blood twin and is left out, which tests/pack.py reports."""
import runpy
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from common import packer, root

real = subprocess.run
replaced = []

with tempfile.TemporaryDirectory() as tmp:
    ours = packer(Path(tmp) / "heddle-blood")

    def run(command, *rest, **options):
        out = Path(command[command.index("-o") + 1]).name if "-o" in command else ""
        if out == "heddle-xz":
            return subprocess.CompletedProcess(command, 1)
        if out == "heddle":
            replaced.append(shutil.copy(ours, command[command.index("-o") + 1]))
            return subprocess.CompletedProcess(command, 0)
        return real(command, *rest, **options)

    subprocess.run = run
    sys.argv = [str(root / "tests/pack.py"), *sys.argv[1:]]
    sys.path.insert(0, str(root))
    runpy.run_path(str(root / "tests/pack.py"), run_name="__main__")
assert len(replaced) == 1
print("the packer was the Blood one")
