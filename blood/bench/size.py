"""The decoder's size, code plus read-only data, in C and in Blood.

python3 blood/bench/size.py [--opt z|s|2]

C is README.md's: -Os -ffreestanding -fno-asynchronous-unwind-tables, with and
without HEDDLE_CHECKED. Blood 0.0.20 has no freestanding target: a library
build brings its runtime and needs libc. This shows what it needs, then takes
the reader out of that library by its internal name, gives it stubs for the
runtime's traps, and links it with no libc and no Blood runtime. The program
must decode a member before its size is printed. The internal name and its
calling convention are not promised by Blood, so this is a measurement and not
a way to embed the reader."""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests"))
from common import build, root

parser = argparse.ArgumentParser()
parser.add_argument("--opt", default="z")
opt = parser.parse_args().opt
FREE = ["-Os", "-ffreestanding", "-fno-asynchronous-unwind-tables"]
START = """
#include <stddef.h>
#include <stdint.h>
extern const uint8_t member[], member_end[], want[];
static uint8_t image[1 << 20], scratch[1 << 20];
static uint32_t load(const uint8_t *p) { return *(const uint32_t *)p; }
__attribute__((noreturn)) static void leave(long s) { __asm__ volatile("syscall" :: "a"(231L), "D"(s)); for (;;); }
typedef struct { uint8_t *at; size_t len; } slice;
#ifdef BLOOD                            /* inside Blood a [u8] is two registers, a mut [u8] the address of a pair */
int inner(const uint8_t *, size_t, slice *, slice *) __asm__(BLOOD);
static int decode(const uint8_t *m, size_t n, uint8_t *d, size_t dn, uint8_t *s, size_t sn)
{
    slice image = { d, dn }, fields = { s, sn };
    return inner(m, n, &image, &fields);
}
#else
int decode(const uint8_t *, size_t, uint8_t *, size_t, uint8_t *, size_t) __asm__("heddle_blood_decode");
#endif
__attribute__((force_align_arg_pointer)) void _start(void)
{
    uint32_t n = load(member + 4);
    int bad = decode(member, (size_t)(member_end - member), image, n, scratch, load(member + 8)) & 1;
    for (uint32_t i = 0; i < n; i++)
        bad |= image[i] != want[i];
    leave(bad);
}
"""


def run(*command, **options):
    return subprocess.run(list(map(str, command)), capture_output=True, text=True, **options)


def sections(path):
    """The sizes of the sections a program loads read-only."""
    parts = {}
    for line in run("readelf", "-SW", path).stdout.splitlines():
        m = re.match(r"\s*\[\s*\d+\]\s+(\S+)\s+(PROGBITS|X86_64_UNWIND)\s+\S+\s+\S+\s+(\S+)\s+\S+\s+(\w*A\w*)\s", line)
        if m and not m[1].startswith((".eh_frame", ".harness")) and "W" not in m[4]:
            parts[m[1]] = int(m[3], 16)
    return parts


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    for checked in (["-DHEDDLE_CHECKED"], []):
        for cc in ("gcc", "clang"):
            sizes = []
            for name in ("unpack", "unsplit"):
                out = work / f"{name}.o"
                subprocess.run([cc, "-std=c11", *FREE, *checked, "-c", root / f"{name}.c", "-o", out], check=True)
                sizes.append(int(run("size", out).stdout.splitlines()[1].split()[0]))
            print(f"C, {cc}, {'checked' if checked else 'trusted'}: {sum(sizes):,} = unpack.c {sizes[0]:,} + unsplit.c {sizes[1]:,}")

    subprocess.run(["cc", "-O2", "-DHEDDLE_CHECKED", "-D_7ZIP_ST", "pack.c", "unpack.c", "unsplit.c", "lzma/LzmaEnc.c",
                    "lzma/LzFind.c", "lzma/Bra86.c", "-o", work / "heddle"], cwd=root, check=True)
    subprocess.run([work / "heddle", "pack", "/usr/bin/ls", work / "member"], check=True)
    (work / "start.c").write_text(START)
    (work / "data.S").write_text(f"""
.section .harness, "aw", @progbits
.globl member, member_end, want
member: .incbin "{work}/member"
member_end:
want: .incbin "/usr/bin/ls"
.section .note.GNU-stack, "", @progbits
""")
    os.environ["BLOOD_CPU"] = "generic"     # the C is for any x86-64 too
    archive = build("heddle.cabi", work / "reader.a", "--opt", opt, "--emit", "staticlib")
    name, = set(re.findall(r" T (blood\$heddle\.cabi_heddle\.cabi\.decode\$\w+)", run("nm", archive).stdout))
    harness = ["gcc", *FREE, "-fno-stack-protector", "-w"]

    # The exported function, as a C program would embed it.
    r = run(*harness, work / "start.c", work / "data.S", "-nostdlib", "-static", "-Wl,--gc-sections", archive,
            "-o", work / "plain")
    needs = sorted(set(re.findall(r"undefined reference to `([^']+)'", r.stderr)))
    print(f"Blood, exported, -nostdlib: link status {r.returncode}, undefined: {' '.join(needs)}")

    # The reader alone, on stubs: every object but the runtime's. What only the exported wrapper
    # calls goes with it.
    (work / "objects").mkdir()
    subprocess.run(["ar", "x", "--output", work / "objects", archive], check=True)
    objects = [o for o in sorted((work / "objects").iterdir()) if " T __blood_export_enter" not in run("nm", o).stdout]
    subprocess.run([*harness, f'-DBLOOD="{name}"', "-c", work / "start.c", "-o", work / "start.o"], check=True)
    subprocess.run(["gcc", "-c", work / "data.S", "-o", work / "data.o"], check=True)
    traps = ["bounds", "bounds_check", "integer_overflow", "assertion_failed"]
    (work / "stubs.c").write_text(
        "".join(f"__attribute__((noreturn)) void __blood_trap_{t}(void) {{ __builtin_trap(); }}\n" for t in traps)
        + "void *memset(void *d, int c, unsigned long n) { char *p = d; while (n--) *p++ = c; return d; }\n"
        "void *memcpy(void *d, const void *s, unsigned long n)"
        " { char *p = d; const char *q = s; while (n--) *p++ = *q++; return d; }\n")
    subprocess.run([*harness, "-fno-builtin", "-fno-tree-loop-distribute-patterns", "-ffunction-sections", "-c",
                    work / "stubs.c", "-o", work / "stubs.o"], check=True)
    r = run("gcc", "-nostdlib", "-static", "-Wl,--gc-sections", "-Wl,--build-id=none",
            *(work / f"{o}.o" for o in ("start", "data", "stubs")), *objects, "-o", work / "alone")
    if r.returncode:
        sys.exit(r.stderr[-3000:])
    print("stubs:", ", ".join(traps), "traps, memset, memcpy")
    code = run(work / "alone").returncode
    print("decodes ls:", "yes" if code == 0 else f"no, status {code}")
    parts = sections(work / "alone")
    symbols = run("nm", "-S", "--size-sort", work / "alone").stdout.splitlines()
    ours = 0
    for line in symbols:
        fields = line.split()
        if len(fields) == 4 and fields[2] in "tTrR":
            size = int(fields[1], 16)
            if fields[3].startswith(("blood$", "qconst")):
                ours += size
                print(f"  {size:6,} {fields[3].split('$')[1] if '$' in fields[3] else fields[3][:12]}")
    print(f"Blood, --opt {opt}, no runtime: {ours:,} bytes of functions and tables; "
          f"with the harness, padding and trap messages .text is {parts['.text']:,} and .rodata {parts['.rodata']:,}")
