"""Pack complete x86-64 files, keeping a selected code range in field streams."""
import argparse
import lzma
import os
import re
import shutil
import struct
import subprocess
import tempfile
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import opcodes
import split

# The readers' window, heddle.h's HEDDLE_WINDOW_BITS, read from there: no
# stream may reach further back (FORMAT.md), so no profile's dict_size is
# larger, and an embedder of heddle_unpack keeps its own streams inside it.
WINDOW = 1 << int(re.search(r"#define HEDDLE_WINDOW_BITS (\d+)",
                            (Path(__file__).resolve().parent / "heddle.h").read_text())[1])

LZMA = dict(id=lzma.FILTER_LZMA1, dict_size=WINDOW, nice_len=96)


# Encoder-only choices for a solid core image. The raw LZMA properties
# are the same as the default member profile.
CORE_LZMA = dict(id=lzma.FILTER_LZMA1, preset=9 | lzma.PRESET_EXTREME,
                 dict_size=1 << 21, mf=lzma.MF_BT3, depth=256, nice_len=64)


def code_bounds(data):
    """File offsets of .text in a little-endian x86-64 ELF or PE."""
    def read(fmt, off):
        return struct.unpack_from("<" + fmt, data, off)

    if data.startswith(b"\x7fELF\x02\x01") and read("H", 18)[0] == 62:
        table, = read("Q", 40)
        step, count, names = read("HHH", 58)
        if step < 64 or names >= count or table + step * count > len(data):
            raise ValueError("invalid ELF section table")
        start, length = read("QQ", table + step * names + 24)
        strings = data[start:start + length]
        for i in range(count):
            entry = table + i * step
            name, kind, flags = read("IIQ", entry)
            if strings[name:name + 6] == b".text\0" and kind == 1 and flags & 4:
                offset, size = read("QQ", entry + 24)
                break
        else:
            raise ValueError("missing executable .text")
    elif data.startswith(b"MZ"):
        pe, = read("I", 60)
        if data[pe:pe + 6] != b"PE\0\0\x64\x86":
            raise ValueError("expected x86-64 PE")
        count, = read("H", pe + 6)
        optional, = read("H", pe + 20)
        for i in range(count):
            entry = pe + 24 + optional + i * 40
            if data[entry:entry + 8] == b".text\0\0\0":
                virtual, _, stored, offset = read("IIII", entry + 8)
                size = min(virtual, stored)
                break
        else:
            raise ValueError("missing PE .text")
    else:
        raise ValueError("supply --code LO HI for a raw image")
    if offset + size > len(data):
        raise ValueError("code runs past end of file")
    return offset, offset + size


def compress(data, filters=None):
    return lzma.compress(data, format=lzma.FORMAT_RAW, filters=filters or [LZMA])


# Each candidate covers fields [start, stop), in order of increasing
# stop. The header goes with the first field, and field 19 is the data.
# A single block can use different properties than a solid member.
GROUPS = (
    (0, 1, 0, 0, 1), (1, 2, 3, 0, 0), (2, 5, 0, 0, 0), (5, 9, 0, 2, 2),
    (0, 9, 0, 0, 2),
    (0, 11, 0, 0, 2), (9, 11, 0, 0, 0),
    (0, 14, 0, 0, 2), (0, 14, 0, 0, 0),
    (9, 18, 1, 2, 2), (11, 18, 1, 2, 2), (11, 18, 0, 1, 2), (14, 18, 0, 1, 2),
    (18, 19, 3, 0, 0),
    (19, 20, 0, 1, 2), (19, 20, 0, 1, 1), (19, 20, 3, 0, 1),
    (19, 20, 3, 0, 3), (19, 20, 2, 0, 1),
    (0, 20, 0, 0, 0), (0, 20, 2, 0, 0),
)


def jcc_xor(fields, inverse=False):
    lengths = struct.unpack_from(f"<{split.NS}I", fields, 8)
    index = split.ORDER.index(split.JCC)
    start = 8 + 4 * split.NS + sum(lengths[:index])
    length = lengths[index]
    if length % 4 or start + length > len(fields):
        raise ValueError("invalid JCC stream")
    data = bytearray(fields)
    prev = 0
    for pos in range(start, start + length, 4):
        value, = struct.unpack_from("<I", data, pos)
        struct.pack_into("<I", data, pos, value ^ prev)
        prev = value ^ prev if inverse else value
    return data


def grouped(fields, profile, size, tokens=None, encoded=None, pool=None):
    """Try overlapping groups, keeping the cheapest path to each boundary.
    Include the block headers and the dictionary's intermediate size."""
    lengths = struct.unpack_from(f"<{split.NS}I", fields, 8)
    head = 8 + 4 * split.NS
    offsets = [0] + [head + sum(lengths[:i]) for i in range(1, split.NS + 1)] + [len(fields)]
    jcc = split.ORDER.index(split.JCC)
    xored = jcc_xor(fields) if lengths[jcc] else None
    tries = []
    for start, stop, lc, lp, pb in GROUPS:
        if start == 0 and stop == split.NS + 1 and len(fields) > 65536:
            continue
        a, b = offsets[start], offsets[stop]
        if a == b:
            tries.append((start, stop, 0, False, None))
            continue
        filters = [dict(profile, lc=lc, lp=lp, pb=pb)]
        props = (pb * 5 + lp) * 9 + lc
        tries.append((start, stop, props, False, later(pool, fields[a:b], filters)))
        if xored is not None and start <= jcc < stop <= split.OP:
            tries.append((start, stop, props, True, later(pool, xored[a:b], filters)))
        if start == split.OP and (encoded or tokens):
            if encoded is None:
                encoded = opcodes.encode(tokens)
            if 0 < len(encoded) <= size:
                tries.append((start, stop, 253, False, later(pool, encoded, filters)))

    best = {0: (0, [], False)}
    for start, stop, props, xor, result in tries:
        if start not in best:
            continue
        cost, path, used_xor = best[start]
        if result:
            block = result()
            if props == 253:
                block = struct.pack("<I", len(encoded)) + block
            if len(block) > LIMIT:
                continue
            cost += 9 + len(block)
            path = path + [(props, block, offsets[stop] - offsets[start])]
        if stop not in best or cost < best[stop][0]:
            best[stop] = cost, path, used_xor or xor
    if split.NS + 1 not in best:
        return None, False
    _, path, used_xor = best[split.NS + 1]
    payload = bytearray()
    for props, block, raw in path:
        payload += struct.pack("<BII", props, len(block), raw)
        payload += block
    return bytes(payload), used_xor


def later(pool, data, filters):
    """compress(data, filters), begun in pool if there is one: what gives
    its bytes. liblzma lets go of Python's lock while it works, so the
    tries of a member compress side by side, the same bytes either way."""
    if pool is None:
        out = compress(data, filters)
        return lambda: out
    return pool.submit(compress, data, filters).result


# A member's header names no LZMA settings: both readers decode a solid
# member with lc/lp/pb 3/0/2 and every stream with an 8 MiB window, so a
# profile may change only how hard the encoder looks.
PRESET_DICT = (1 << 18, 1 << 20, 1 << 21, 1 << 22, 1 << 22, 1 << 23, 1 << 23, 1 << 24, 1 << 25, 1 << 26)


# Every length in a member is a u32, and the C reader takes the member's own
# length as one: so does the member, header and all.
LIMIT = 0xFFFFFFFF


def check_profile(profile):
    level = profile.get("preset", 6) & 0x1F
    if profile.get("id") != lzma.FILTER_LZMA1 or level > 9:
        raise ValueError("a profile is one LZMA1 filter")
    if profile.get("dict_size", PRESET_DICT[level]) > WINDOW:
        raise ValueError("a profile's dict_size is at most 8 MiB, the readers' window")
    if (profile.get("lc", 3), profile.get("lp", 0), profile.get("pb", 2)) != (3, 0, 2):
        raise ValueError("a profile keeps lc/lp/pb 3/0/2, which the readers assume")


def member(fields, size, profile=LZMA, tokens=None, encoded=None):
    """A member of fields, an image of size bytes split (split.split()):
    tokens, the split's, for the opcode dictionary, or encoded, the
    dictionary made already (opcodes.encode(tokens), as split.fields()
    gives it)."""
    check_profile(profile)
    if size > 0xFFFFFF00 or len(fields) > LIMIT:
        raise ValueError("an image is at most 0xffffff00 bytes")
    with ThreadPoolExecutor(min(8, os.cpu_count() or 1)) as pool:
        solid = later(pool, fields, [profile])
        magic = b"HDS2"
        # Very small members cannot recover the block headers.
        blocks = grouped(fields, profile, size, tokens, encoded, pool) if len(fields) >= 1024 else (None, False)
        payload = solid()
    if blocks[0] is not None and len(blocks[0]) < len(payload):
        payload = blocks[0]
        magic = b"HDX2" if blocks[1] else b"HDB2"
    if 16 + len(payload) > LIMIT:
        raise ValueError("a member is at most 4 GiB - 1 bytes, the C reader's limit")
    header = struct.pack("<4sII", magic, size, len(fields))
    return header + struct.pack("<I", zlib.crc32(payload, zlib.crc32(header))) + payload


def pack(data, bounds=None, profile=LZMA, native=None):
    """The member of data, its code at bounds (file offsets [lo, hi)), else
    its .text. native: the C packer built for this machine (split.native()),
    which makes the fields and their dictionary, the same bytes as split()
    and opcodes.encode() at C's speed; LZMA is still this module's."""
    lo, hi = bounds if bounds is not None else code_bounds(data)
    if native is not None:
        fields, encoded = split.fields(native, data, lo, hi)
        return member(fields, len(data), profile, encoded=encoded)
    tokens = []
    fields = split.split(data, lo, hi, tokens=tokens)
    return member(fields, len(data), profile, tokens)


def expand(payload, need, profile):
    """A stream is whole when liblzma reads it to its end marker, without
    error, as exactly need bytes, with no byte of payload left over."""
    decoder = lzma.LZMADecompressor(format=lzma.FORMAT_RAW, filters=[profile])
    try:
        fields = decoder.decompress(payload, max_length=need + 1)
    except lzma.LZMAError as exc:
        raise ValueError(f"invalid compressed stream: {exc}") from None
    if len(fields) != need or not decoder.eof or decoder.unused_data:
        raise ValueError("invalid compressed length")
    return fields


def unpack(data, limit=256 << 20):
    fields, size, magic = expand_member(data, limit)
    return split.join(fields, size, magic == b"HDL1")


def expand_member(data, limit=256 << 20):
    """A member's fields, its image size and its tag."""
    magic, size, need, crc = struct.unpack_from("<4sIII", data)
    payload = data[16:]
    if magic not in (b"HDL1", b"HDS2", b"HDB2", b"HDX2") or max(size, need) > limit:
        raise ValueError("invalid header or size limit exceeded")
    if zlib.crc32(payload, zlib.crc32(data[:12])) != crc:
        raise ValueError("checksum mismatch")
    if magic in (b"HDL1", b"HDS2"):
        return expand(payload, need, LZMA), size, magic
    fields = bytearray()
    pos = 0
    while pos < len(payload):
        if len(payload) - pos < 9:
            raise ValueError("invalid block")
        props, packed, raw = struct.unpack_from("<BII", payload, pos)
        pb, rem = divmod(props, 45)
        lp, lc = divmod(rem, 9)
        pos += 9
        if raw > need - len(fields) or packed > len(payload) - pos:
            raise ValueError("invalid block")
        if props == 253:
            if packed < 4:
                raise ValueError("invalid opcode block")
            encoded, = struct.unpack_from("<I", payload, pos)
            if encoded > size:
                raise ValueError("invalid opcode block")
            tokens = expand(payload[pos+4:pos+packed], encoded, dict(LZMA, lc=3, lp=0, pb=0))
            fields.extend(opcodes.decode(tokens, raw))
        else:
            if pb > 4 or lp + lc > 3:
                raise ValueError("invalid block properties")
            fields.extend(expand(payload[pos:pos+packed], raw, dict(LZMA, lc=lc, lp=lp, pb=pb)))
        pos += packed
    if len(fields) != need:
        raise ValueError("incomplete blocks")
    if magic == b"HDX2":
        fields = jcc_xor(fields, inverse=True)
    return bytes(fields), size, magic


def compare(data, bounds=None, profile=LZMA):
    tokens = []
    fields = split.split(data, *(bounds if bounds is not None else code_bounds(data)), tokens=tokens)
    bcj2 = None
    seven = shutil.which("7z") or shutil.which("7zz")
    if seven:
        with tempfile.TemporaryDirectory() as tmp:
            coder = "LZMA:d=8m:fb=96"
            subprocess.run([seven, "a", "-m0=BCJ2", "-m1=" + coder, "-m2=" + coder,
                            "-m3=" + coder, "-mb0:1", "-mb0s1:2", "-mb0s2:3",
                            "-sibin", "a.7z"], cwd=tmp, input=data, check=True,
                           stdout=subprocess.DEVNULL)
            listing = subprocess.check_output([seven, "l", "-slt", "a.7z"], cwd=tmp,
                                              env=dict(os.environ, LC_ALL="C"), text=True)
            bcj2 = int(re.search(r"^Packed Size = (\d+)", listing, re.M)[1])
    return (len(data), len(compress(data, [profile])), len(compress(data, [dict(id=lzma.FILTER_X86), profile])),
            bcj2, len(member(fields, len(data), profile, tokens)) - 16)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    cmds = parser.add_subparsers(dest="cmd", required=True)
    for name in ("pack", "unpack", "compare"):
        cmd = cmds.add_parser(name)
        cmd.add_argument("input", type=Path)
        if name != "compare":
            cmd.add_argument("output", type=Path)
        if name != "unpack":
            cmd.add_argument("--code", nargs=2, type=lambda s: int(s, 0), metavar=("LO", "HI"))
            # The encoder's setting, over LZMA's, as pack.c takes it.
            cmd.add_argument("--dict-size", type=lambda s: int(s, 0))
            cmd.add_argument("--nice-len", type=lambda s: int(s, 0))
            cmd.add_argument("--depth", type=lambda s: int(s, 0))
            cmd.add_argument("--mf", choices=("hc3", "hc4", "bt2", "bt3", "bt4"))
            cmd.add_argument("--mode", choices=("fast", "normal"))
    args = parser.parse_args()
    profile = dict(LZMA)
    for key in ("dict_size", "nice_len", "depth"):
        if getattr(args, key, None) is not None:
            profile[key] = getattr(args, key)
    if getattr(args, "mf", None):
        profile["mf"] = getattr(lzma, "MF_" + args.mf.upper())
    if getattr(args, "mode", None):
        profile["mode"] = getattr(lzma, "MODE_" + args.mode.upper())
    try:
        data = args.input.read_bytes()
        if args.cmd == "compare":
            print("input\tLZMA\tx86 BCJ\tBCJ2\theddle")
            print(*("n/a" if n is None else n for n in compare(data, args.code, profile)), sep="\t")
        else:
            args.output.write_bytes(unpack(data) if args.cmd == "unpack" else pack(data, args.code, profile))
    except (ValueError, OSError, struct.error, lzma.LZMAError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"heddle: {exc}\n")


if __name__ == "__main__":
    main()
