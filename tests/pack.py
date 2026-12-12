"""The C packer (pack.c) held to the Python one. Optional corpus: FILE or
FILE:LO:HI (file offsets).

Builds pack.c with AddressSanitizer and UndefinedBehaviorSanitizer, and
again with liblzma when its header is installed; with CC=cl, MSVC's
AddressSanitizer alone. The first input is the program compare is tried on. For every input, the C
member's fields equal the Python split's byte for byte, its opcode
dictionary (if it chose one) is opcodes.encode's, both readers read the
other packer's members, and the liblzma build's members are the Python
packer's byte for byte, given the same encoder setting (PROFILE). The
fields command gives the Python split's fields and opcodes.encode's
dictionary, and heddle.pack with native= the Python packer's member."""
import atexit
import lzma
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

here = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(here))
import heddle
import opcodes
import split

# The C packer's one encoder setting, as a Python profile.
PROFILE = dict(heddle.CORE_LZMA, dict_size=heddle.WINDOW)

cc = os.environ.get("CC", "cc")
tmp = Path(tempfile.mkdtemp())
atexit.register(shutil.rmtree, tmp)
ours = [here / "pack.c", here / "unpack.c", here / "unsplit.c"]
packers = {"sdk": tmp / "heddle"}
# tests/window.c: pack.c's compress() as an embedder calls it, each build.
window = [here / "tests" / "window.c", *ours[1:]]
windows = {"sdk": tmp / "window"}
if Path(cc).stem.lower() == "cl":
    flags = [cc, "/nologo", "/std:c11", "/O1", "/Zi", "/fsanitize=address", "/D_7ZIP_ST", f"/Fo{tmp}\\",
             f"/Fd{tmp}\\"]
    objects = [tmp / (source + ".obj") for source in ("LzmaEnc", "LzFind", "Bra86")]
    subprocess.run([*flags, "/c", *(here / "lzma" / (o.stem + ".c") for o in objects)], check=True)
    subprocess.run([*flags, "/W4", "/WX", "/DHEDDLE_CHECKED", *ours, *objects, f"/Fe{packers['sdk']}"],
                   check=True)
    subprocess.run([*flags, "/W4", "/WX", "/DHEDDLE_CHECKED", *window, *objects, f"/Fe{windows['sdk']}"],
                   check=True)
else:
    flags = [cc, "-std=c11", "-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    # LZMA SDK 9.20 calls its match finder through function pointers whose
    # parameter it casts to void *; clang's function check, which GCC has
    # not, is left out for those three files alone.
    sdk = flags + ["-fno-sanitize=function"] * ("clang" in Path(cc).name)
    objects = []
    for source in ("LzmaEnc.c", "LzFind.c", "Bra86.c"):
        objects.append(tmp / (source + ".o"))
        subprocess.run([*sdk, "-D_7ZIP_ST", "-c", here / "lzma" / source, "-o", objects[-1]], check=True)
    strict = [*flags, "-Wall", "-Wextra", "-Werror", "-DHEDDLE_CHECKED"]
    subprocess.run([*strict, *ours, "-D_7ZIP_ST", *objects, "-o", packers["sdk"]], check=True)
    subprocess.run([*strict, *window, "-D_7ZIP_ST", *objects, "-o", windows["sdk"]], check=True)
    if subprocess.run([*strict, *ours, "-DHEDDLE_LIBLZMA", objects[2], "-llzma", "-o", tmp / "heddle-xz"],
                      capture_output=True).returncode == 0:
        packers["liblzma"] = tmp / "heddle-xz"
        subprocess.run([*strict, *window, "-DHEDDLE_LIBLZMA", objects[2], "-llzma", "-o", tmp / "window-xz"],
                       check=True)
        windows["liblzma"] = tmp / "window-xz"
if "liblzma" not in packers:
    print("liblzma: not built here, so its build is not tested")


def run(packer, *args, ok=True):
    # A refusal exits at once: what it had allocated is not a leak.
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0") if not ok else None
    r = subprocess.run([packers[packer], *map(str, args)], capture_output=True, env=env)
    if ok and r.returncode:
        sys.exit(f"{packer} {' '.join(map(str, args))}: {r.stderr.decode()}")
    r.stderr = r.stderr.replace(b"\r\n", b"\n")
    return r


def blocks(member):
    out, pos = [], 16
    while pos < len(member):
        props, packed, raw = struct.unpack_from("<BII", member, pos)
        out.append((props, member[pos + 9:pos + 9 + packed], raw))
        pos += 9 + packed
    return out


count = 0


def check(name, data, bounds=None):
    """bounds None: the packers find .text themselves."""
    global count
    image, out = tmp / "image", tmp / "out"
    image.write_bytes(data)
    code = ["--code", *bounds] if bounds is not None else []
    tokens = []
    fields = split.split(data, *(bounds if bounds is not None else heddle.code_bounds(data)), tokens=tokens)
    python = heddle.member(fields, len(data), heddle.LZMA, tokens)
    for packer in packers:
        run(packer, "pack", image, tmp / "member", *code)
        member = (tmp / "member").read_bytes()
        got, size, magic = heddle.expand_member(member)
        assert got == fields, f"{name}: {packer}'s fields are not the Python split's"
        assert heddle.unpack(member) == data, name
        dictionaries = [stream for props, stream, raw in blocks(member) if props == 253] \
            if magic in (b"HDB2", b"HDX2") else []
        assert name != "forms" or dictionaries, "the forms are not in a dictionary block"
        for stream in dictionaries:
            n, = struct.unpack_from("<I", stream)
            table = heddle.expand(stream[4:], n, dict(heddle.LZMA, pb=0))
            assert table == opcodes.encode(tokens), f"{name}: {packer}'s opcode dictionary"
        if packer == "liblzma":
            assert member == heddle.member(fields, len(data), PROFILE, tokens), f"{name}: not Python's member"
        lo, hi = bounds if bounds is not None else heddle.code_bounds(data)
        got, encoded = split.fields(packers[packer], data, lo, hi)
        assert got == fields, f"{name}: {packer}'s fields command is not the Python split"
        assert encoded == (opcodes.encode(tokens) if tokens else b""), f"{name}: {packer}'s fields dictionary"
        if packer == "sdk":
            assert heddle.pack(data, bounds, native=packers[packer]) == python, f"{name}: pack(native=)"
        for written in (member, python):          # the C reader, through the command
            (tmp / "member").write_bytes(written)
            run(packer, "unpack", tmp / "member", out)
            assert out.read_bytes() == data, name
    count += 1
    return member


system = os.environ.get("SystemRoot", "C:/Windows") + "/System32/"
programs = sys.argv[1:] or ([system + name for name in ("notepad.exe", "cmd.exe", "kernel32.dll")]
                            if os.name == "nt" else ["/usr/bin/ls", "/usr/bin/true", "/usr/bin/sed", "/usr/bin/xz"])
for i, name in enumerate(programs):
    parts = name.rsplit(":", 2)          # FILE:LO:HI, FILE a Windows path too
    path, bounds = (parts[0], parts[1:]) if len(parts) == 3 else (name, [])
    bounds = tuple(int(b, 0) for b in bounds) or None
    check(name, Path(path).read_bytes(), bounds)
    if i == 0:
        sample, sample_code = path, bounds

rng = random.Random(3801)
for n in range(64):
    data = rng.randbytes(n)
    lo = rng.randrange(n + 1)
    check(f"random {n}", data, (lo, rng.randint(lo, n)))
check("prefixes", bytes([0x66]) * 4096, (0, 4096))
check("bytes", bytes(range(256)), (3, 250))

# Many forms with ties, repeated often enough that the
# dictionary block is chosen: three prefixes, REX, a two-byte opcode with a
# ModRM byte and no operand, and a register ModRM, each two to four times.
TWO = [b for b in range(256) if split.TWO[b] == 8 and b not in (0x38, 0x3A)]
forms = [bytes([0x66, 0x67, 0x2E, 0x40 + i % 16, 0x0F, TWO[i // 16 % len(TWO)], 0xC0 + i // 16 // len(TWO)])
         for i in range(65025 + 100)]
assert len(set(forms)) == len(forms)
# A repeat makes a dictionary, even for the forms seen only once. The
# last hundred fall past the wire limit and need several literal spans.
full = forms + [forms[0]]
image = b"".join(full)
table = opcodes.encode(full)
assert struct.unpack_from("<H", table)[0] == 65025
assert opcodes.decode(table, len(image)) == image
for exe in packers.values():
    assert split.fields(exe, image, 0, len(image))[1] == table
ops = [f for i, f in enumerate(forms[:9000]) for _ in range(2 + i % 3)]
rng.shuffle(ops)
once = b"".join(b"\x3e" + f for f in forms[:100])   # eight-byte forms must be literals
ops = b"".join(ops[:5000]) + once + b"".join(ops[5000:])
check("forms", ops, (0, len(ops)))

# Common neighboring forms share a row, stopping at seven bytes. A
# different predecessor must still leave the second form on its own.
chain = [bytes([b]) for b in range(0x50, 0x58)]
paired = chain * 120 + [b"\x90", chain[1]] * 20
paired += forms[:9000]
image = b"".join(paired)
table = opcodes.encode(paired)
# Four short tags for the chain, its last byte, NOP and the unpaired
# form. Of the 9,000 other forms, 187 still get a short tag.
rows, = struct.unpack_from("<H", table)
assert rows == 64 * 255 + 1
assert len(table) == 2 + 8 * rows + 2 * 120 + 2 * 20 + 2 * 9000 - 187
assert opcodes.decode(table, len(image)) == image
for exe in packers.values():
    assert split.fields(exe, image, 0, len(image))[1] == table

# A PE the packers find .text in, holding real code, and malformed headers
# both refuse with the same words.
def pe(text, machine=0x8664, name=b".text\0\0\0", sections=1):
    head = bytearray(64)
    head[:2] = b"MZ"
    struct.pack_into("<I", head, 60, 64)
    head += b"PE\0\0" + struct.pack("<HH12xHH", machine, sections, 0, 0x22)
    head += name + struct.pack("<IIII16x", len(text), 0x1000, len(text), 512)
    return bytes(head.ljust(512, b"\0")) + text


real = Path(sample).read_bytes()
lo, hi = sample_code or heddle.code_bounds(real)
text = real[lo:min(hi, lo + 32768)]
check("PE", pe(text))
elf = bytearray(64)                     # a string table past the section count
elf[:6] = b"\x7fELF\x02\x01"
struct.pack_into("<H", elf, 18, 62)
struct.pack_into("<Q", elf, 40, 64)
struct.pack_into("<HHH", elf, 58, 64, 1, 1)
for data in (pe(text, machine=0x14C), pe(text, name=b".data\0\0\0"), pe(text, sections=0), bytes(elf),
             b"not a program"):
    try:
        heddle.code_bounds(data)
        raise AssertionError("Python found code")
    except ValueError as exc:
        reason = str(exc)
    (tmp / "image").write_bytes(data)
    for packer in packers:
        r = run(packer, "pack", tmp / "image", tmp / "member", ok=False)
        assert r.returncode == 1 and r.stderr.decode() == f"heddle: {reason}\n", (reason, r.stderr)
(tmp / "image").write_bytes(bytes(100))
for args in (("pack", tmp / "image", tmp / "member", "--code", 5, 101), ("pack", tmp / "image", tmp / "member", "--code", 9, 8)):
    r = run("sdk", *args, ok=False)
    assert r.returncode == 1 and b"invalid image size or code bounds" in r.stderr, r.stderr
for args in (("pack", tmp / "image"), ("unpack", tmp / "image", tmp / "out", "--code", 0, 1), ("mend",),
             ("pack", tmp / "image", tmp / "member", "--code", "0x", 1)):
    assert run("sdk", *args, ok=False).returncode == 2, args
for lo, hi in ((5, 101), (9, 8)):
    try:
        split.fields(packers["sdk"], bytes(100), lo, hi)
        raise AssertionError("the fields command took bounds outside the image")
    except ValueError as exc:
        assert str(exc) == "invalid image size or code bounds", exc
run("sdk", "pack", tmp / "image", tmp / "member", "--code", 3, 50)
member = bytearray((tmp / "member").read_bytes())
member[20] ^= 1
(tmp / "member").write_bytes(member)
r = run("sdk", "unpack", tmp / "member", tmp / "out", ok=False)
assert r.returncode == 1 and r.stderr == b"heddle: invalid member\n", r.stderr

# The encoder's setting as options: a window small enough that a repeat
# past it is lost (floplib's core takes heddle.CORE_LZMA's 2 MiB so), and
# one that changes every key. The liblzma build gives the Python packer's
# member with the same profile; each build's member reads back.
head = rng.randbytes(1 << 16)
far = head + rng.randbytes(3 << 15) + head
settings = ((["--dict-size", 1 << 16], dict(PROFILE, dict_size=1 << 16)),
            (["--dict-size", 1 << 20, "--nice-len", 32, "--depth", 0, "--mf", "bt4", "--mode", "fast"],
             dict(PROFILE, dict_size=1 << 20, nice_len=32, depth=0, mf=lzma.MF_BT4, mode=lzma.MODE_FAST)),
            (["--mf", "hc4", "--nice-len", 16], dict(PROFILE, mf=lzma.MF_HC4, nice_len=16)))
(tmp / "image").write_bytes(far)
for packer in packers:
    run(packer, "pack", tmp / "image", tmp / "member", "--code", 0, 0)
    whole = (tmp / "member").read_bytes()
    for options, profile in settings:
        run(packer, "pack", tmp / "image", tmp / "member", "--code", 0, 0, *options)
        member = (tmp / "member").read_bytes()
        assert heddle.unpack(member) == far, options
        if packer == "liblzma":
            assert member == heddle.pack(far, (0, 0), profile), f"{options}: not Python's member"
        if options[:2] == ["--dict-size", 1 << 16]:
            assert len(member) > len(whole) + 60000, "the window is not the one given"
# An embedder's stream asking for a window past the readers' (64 MiB) is
# written inside it all the same, by each build, and heddle_unpack reads it.
for build, exe in windows.items():
    r = subprocess.run([exe], capture_output=True)
    assert not r.returncode, f"{build}: {r.stderr.decode()}"
for options in (["--dict-size", heddle.WINDOW + 1], ["--dict-size", 4095], ["--nice-len", 274], ["--mf", "bt5"],
                ["--mode", "ultra"], ["--depth", 1 << 32]):
    assert run("sdk", "pack", tmp / "image", tmp / "member", *options, ok=False).returncode == 2, options
for cmd in (["fields", tmp / "image", tmp / "out"], ["unpack", tmp / "member", tmp / "out"]):
    assert run("sdk", *cmd, "--mf", "bt4", ok=False).returncode == 2, cmd

# Compare: the heddle column is the member's payload; with liblzma, the
# LZMA and x86 BCJ columns are liblzma's with the same setting, so the
# SDK's x86 converter is liblzma's. BCJ2 is 7-Zip's, as Python asks it.
data = Path(sample).read_bytes()
python = heddle.compare(data, sample_code)
code = ["--code", *sample_code] if sample_code else []
for packer in packers:
    head, row = run(packer, "compare", sample, *code).stdout.decode().splitlines()
    assert head == "input\tLZMA\tx86 BCJ\tBCJ2\theddle", head
    row = row.split("\t")
    run(packer, "pack", sample, tmp / "member", *code)
    assert int(row[0]) == len(data) and int(row[4]) == len((tmp / "member").read_bytes()) - 16, row
    assert row[3] == str(python[3]) if python[3] is not None else row[3] == "n/a", (row, python)
    if packer == "liblzma":
        assert int(row[1]) == len(heddle.compress(data, [PROFILE])), row
        assert int(row[2]) == len(heddle.compress(data, [dict(id=lzma.FILTER_X86), PROFILE])), row
print(f"{count} inputs packed alike by {' and '.join(packers)}")
