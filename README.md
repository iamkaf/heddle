# heddle

![MIT license](https://shieldcn.dev/badge/License-MIT-527a79.svg?variant=secondary)

Heddle is a filter that helps LZMA compress x86-64 machine code. Before compression it sorts each instruction's fields into separate streams, so opcodes sit next to opcodes and displacements next to displacements. It was built for Pinion, a game that has to fit on one floppy disk. On Pinion's core, Heddle comes out 130,325 bytes smaller than BCJ2. The wire format, version 2, is documented in [FORMAT.md](FORMAT.md), and the readers still accept version 1 members.

| Input | Original | Plain LZMA | x86 BCJ + LZMA | BCJ2 + LZMA | Heddle |
|---|---:|---:|---:|---:|---:|
| Game core | 1,380,260 | 718,075 | 694,385 | 682,071 | 551,746 |
| true | 32,304 | 11,787 | 11,343 | 11,244 | 11,006 |
| ls | 153,400 | 62,685 | 60,315 | 58,679 | 53,932 |
| sed | 119,888 | 54,021 | 51,483 | 50,068 | 45,760 |
| xz | 103,312 | 41,058 | 38,382 | 37,889 | 33,991 |
| Linked PE | 15,872 | 7,593 | 7,508 | 7,441 | 7,044 |

On the four Unix programs, BCJ2 already gets most of the gain. On `true`, Heddle is only 238 bytes smaller than BCJ2, less than the extra size of Heddle's decoder. For small programs, a custom decoder can cost more than the filter saves.

| Decoder | unpack.c (LZMA and member) | Filter | Total |
|---|---:|---:|---:|
| Plain LZMA1 | 1,365 | 0 | 1,365 |
| XZ x86 BCJ | 1,365 | 448 | 1,813 |
| 7-Zip BCJ2 | 1,365 | 1,043 | 2,408 |
| Heddle, trusted raw path | 1,365 | 1,418 | 2,783 |
| Heddle, checked member | 2,473 | 1,721 | 4,194 |
| Heddle, checked member, caller's state | 2,653 | 1,908 | 4,561 |

Every column uses the same inputs. The game core is the raw image of Pinion commit c00684d, with its code at file offsets [8192, 1250955). The other five are fixed programs from a private corpus. Sizes cover the whole input file. Heddle filters only the .text section (for the raw image, the linked code range), while BCJ and BCJ2 scan the whole file. Plain LZMA, x86 BCJ and Heddle use Python's liblzma with raw LZMA1, an 8 MiB dictionary and nice length 96. That is the default profile, and the core uses it too. BCJ2 is 7-Zip 26.04 with three LZMA streams at the same settings plus a range-coded control stream, and its size is the packed size 7-Zip reports. Container headers are left out: a Heddle member adds a 16-byte header on top. The nine-byte headers of a member's blocks are part of the payload, so they are counted.

Decoder sizes are for x86-64, built with GCC 16.2 using `-Os -ffreestanding -fno-asynchronous-unwind-tables`, and count code plus read-only data. Heddle's rows compile `unpack.c` and `unsplit.c` without and with `HEDDLE_CHECKED`, and the last adds `HEDDLE_STATE` ([Decode on several threads](#decode-on-several-threads)). The checked build is bigger mainly because its `unpack.c` also handles the member header, checksum, blocks and dictionary, and applies the whole-stream rule (FORMAT.md). The XZ 5.8.2 figure covers the standalone decode entry point, the shared x86 conversion routine and its mask table. The 7-Zip 26.01 figure covers `Bcj2Dec_Init` and `Bcj2Dec_Decode`. Both were measured once from source and paired with Heddle's trusted LZMA decoder for comparison. A real BCJ2 integration would also need storage and dispatch for its multiple streams.

## Try a file

The packer is `pack.c`, written in C11, with the LZMA encoder vendored in `lzma/`. It has no dependencies and builds with a single command using GCC or Clang on Linux, or Apple's clang on macOS. An arm64 Mac can pack x86-64 programs too. Pre-built binaries for Linux (x86-64 and arm64), macOS and Windows are attached to each [release](https://github.com/iamkaf/heddle/releases). To build it yourself, run these commands from the repository root:

```sh
cc -O2 -DHEDDLE_CHECKED -D_7ZIP_ST pack.c unpack.c unsplit.c lzma/LzmaEnc.c lzma/LzFind.c lzma/Bra86.c -o heddle
./heddle compare /usr/bin/ls
./heddle pack /usr/bin/ls ls.hdl
./heddle unpack ls.hdl ls.out
cmp /usr/bin/ls ls.out
./heddle pack image.bin image.hdl --code 0x2000 0x8000
./heddle fields image.bin image.fields --code 0x2000 0x8000
```

On Windows, build it with MSVC from a Developer Command Prompt (Visual Studio 2022 Build Tools). MinGW hasn't been tested.

```bat
cl /O2 /DHEDDLE_CHECKED /D_7ZIP_ST pack.c unpack.c unsplit.c lzma/LzmaEnc.c lzma/LzFind.c lzma/Bra86.c /Fe:heddle.exe
```

`pack` and `compare` compress with an 8 MiB window, the BT3 match finder, depth 256 and nice length 64 unless told otherwise. `--dict-size N` (from 4 KiB to the readers' 8 MiB), `--mf hc3|hc4|bt2|bt3|bt4`, `--depth N` (0 for the finder's default), `--nice-len N` and `--mode fast|normal` change how the encoder looks for matches, as a Python profile's keys of the same names do. The packer chooses the block boundaries and each block's lc/lp/pb from the options in [FORMAT.md](FORMAT.md).

```sh
./heddle pack image.bin image.hdl --code 0x2000 0x8000 --dict-size 0x200000
```

Heddle finds the code in little-endian x86-64 ELF and PE files by their .text section. For files without section headers, and for raw images, pass the code's file offsets with `--code LO HI`, where `LO` is inclusive and `HI` is exclusive. `compare` also measures BCJ2 if `7z` or `7zz` is installed. Every `pack` decodes its output with the C reader before writing it. `unpack` restores the file's contents but not its permissions. `fields` runs the filter alone, for a packer that compresses elsewhere: it writes the length of the fields as a little-endian u32, the fields (the bytes a member's LZMA streams hold, FORMAT.md), then the opcode dictionary `opcodes.encode` makes of them, which is empty when no form repeats. It too checks its fields with the C reader first.

`pack.c` is the packer to use. `heddle.py`, with `split.py` and `opcodes.py`, is the Python reference implementation the format was developed in, and `tests/pack.py` checks the C packer against it. `python3 heddle.py` accepts the same commands and setting options as `./heddle`, its options over `heddle.LZMA`'s. Its API is:

- `heddle.pack(data, bounds=None, profile=heddle.LZMA, native=None)`. A profile controls how hard the encoder searches. It must keep the solid stream's lc/lp/pb at 3/0/2 and use a window of at most 8 MiB. With `native`, the path of the C packer built for this machine, the C packer makes the fields and the opcode dictionary and Python compresses them: the same member, several times faster. `split.native(build)` builds it with `$CC` (Clang on Windows) and keeps it in the directory `build`, named by a hash of the compiler and the files, so it is built once.
- `heddle.unpack(member, limit=256 << 20)`
- `heddle.compare(data, bounds=None)`

On a Ryzen 9 7900X, packing Pinion's core takes 1.16 seconds with `heddle.pack`, 0.39 seconds with `native` and 0.36 seconds with the C packer (medians of five runs). Both packers compress candidate streams in parallel.

The encoder in `lzma/` is Igor Pavlov's LZMA SDK 9.20 from [7-zip.org](https://www.7-zip.org/a/lzma920.tar.bz2), unmodified and in the public domain (`lzma/LICENSE`). With the C packer's defaults it packs Pinion's core to 552,169 bytes. The same settings with liblzma give 552,080 bytes. On the five other programs the SDK packs to 151,551 bytes in total, against 151,733 from the Python packer with the table's settings. To compress with liblzma instead, build with `-DHEDDLE_LIBLZMA -llzma` in place of `lzma/LzmaEnc.c` and `lzma/LzFind.c`. That build's output is byte-identical to the Python packer's with the same settings.

## Embed the decoder

Compile `unpack.c` and `unsplit.c` with `HEDDLE_CHECKED` defined, and include `heddle.h`. The decoder uses only integer arithmetic, fixed static tables and four-byte copies. It needs a little-endian machine and never allocates memory.

```sh
cc -std=c11 -Os -ffreestanding -DHEDDLE_CHECKED -c unpack.c unsplit.c
```

```c
#include "heddle.h"

int restore(const uint8_t *member, uint32_t member_bytes,
            uint8_t *image, uint32_t image_capacity,
            uint8_t *scratch, uint32_t scratch_capacity)
{
    return heddle_decode(member, member_bytes, image, image_capacity,
                         scratch, scratch_capacity);
}
```

To size the buffers, read the member's 16-byte header first. Its first four bytes are a tag naming the layout. Version 2 writes `HDS2` for a single LZMA stream, `HDB2` for independently compressed blocks, and `HDX2` for blocks whose consecutive long conditional branch targets are XORed. Version 2 readers also read version 1's `HDL1`. The little-endian u32s at offsets 4 and 8 give the output size and the scratch size. Check both against your application's memory budget before allocating, and pass each buffer's real capacity. On success the decoder clears the part of the scratch buffer it used. For a dictionary block, the decoder briefly uses the output buffer to hold the block's intermediate bytes before it rebuilds the fields. [FORMAT.md](FORMAT.md) documents the full layout, the size limits and the rule both readers use to accept an LZMA stream.

Peak memory is the member, the output and the scratch buffer, plus 16,406 bytes of static decoder state (measured on x86-64) and a small stack. Scratch is usually the image size plus 84 bytes, plus padding for at most one partial instruction. The three buffers must not overlap, and calls to `heddle_decode` must not run concurrently. All stored sizes are 32-bit. The CRC-32 catches accidental damage, and the checked decoder also checks every stream boundary independently of the CRC. Builds without `HEDDLE_CHECKED` instead expose the low-level routines `heddle_unpack` and `heddle_unsplit`, for stubs that decode trusted, already verified streams. Every stream either reads, a member's or an embedder's own, keeps its match distances inside the 8 MiB window, `HEDDLE_WINDOW_BITS` in `heddle.h`: the C packer's encoder never writes a wider one, whatever window it is asked for, and `heddle.WINDOW` is the same number, read from that header.

### Decode on several threads

Define `HEDDLE_STATE` as well when you compile `unpack.c` and `unsplit.c`. They then hold no static state and give `heddle_decode_with`, which takes the state from you, in place of `heddle_decode`. Give each thread a `heddle_state` of its own:

```sh
cc -std=c11 -Os -ffreestanding -DHEDDLE_CHECKED -DHEDDLE_STATE -c unpack.c unsplit.c
```

```c
heddle_state state;             /* 16 KB: on the stack, or wherever you like */
int damaged = heddle_decode_with(&state, member, member_bytes, image, image_capacity,
                                 scratch, scratch_capacity);
```

The state needs no setting up and can be used again for the next member. Without `HEDDLE_STATE` you get the smaller static decoder, `heddle_decode`.

### Use less scratch memory

With `HEDDLE_STATE`, the scratch buffer may overlap the output, and the image is put together over the fields it is made from. `heddle_gap` says how many bytes after the output the scratch must start, so one buffer of that gap and the scratch size holds both:

```c
uint32_t gap = heddle_gap(member, member_bytes);
uint8_t *buffer = malloc((size_t)gap + scratch_bytes);  /* the image ends up at its start */
int damaged = heddle_decode_with(&state, member, member_bytes, buffer, image_bytes,
                                 buffer + gap, scratch_bytes);
```

The gap is a 16th of the image, or the size of the member's largest dictionary block before expansion (FORMAT.md) if that is more. Counting the member, the buffers and the state, one buffer takes 24% to 33% less memory than two on the inputs above: 2,530,246 bytes instead of 3,328,726 for the game core. Decoding takes up to 2% longer than with separate buffers.

## Why the transform works

Opcodes tend to resemble other opcodes, and stack offsets tend to repeat. In ordinary machine code these fields are interleaved, which hides the repetition from LZMA. Heddle walks the instructions and sorts their fields into 19 streams, such as opcodes, displacements and immediates. Calls, long conditional branches and RIP-relative references are stored as offsets into the image, so every reference to the same target has the same bytes. LZMA then finds those repeats close together.

The packer tries several ways to group adjacent fields and keeps the smallest combination, counting every block header. It also tries a dictionary for the opcode stream. A row can hold up to seven bytes, so forms that usually occur together can share a tag. In large dictionaries the packer groups short tags by which bytes usually follow them. LZMA uses the high three bits of the previous byte to choose a literal model for this stream, so these tags share a model. The field order stays the same throughout.

The decoder's walker decides each step using only bytes it has already restored, so it makes the same choices as the packer's. An unfamiliar instruction, such as one with a vector prefix, can knock the walker out of step with the real instruction boundaries. That costs compression but not correctness: both walkers still agree, even on a partial final instruction. And since every pack decodes its output before writing it, a member the walkers disagree on is never written.

Heddle builds on earlier work. BCJ converts branch targets, BCJ2 moves branch operands into separate streams, and kkrunchy showed that grouping x86 instruction fields pays off for small executables. Heddle applies that approach to x86-64, with a C packer and a freestanding C decoder. See [XZ BCJ](https://tukaani.org/xz/liblzma-api/bcj_8h.html), [7-Zip BCJ2](https://github.com/ip7z/7zip/blob/main/C/Bcj2.h) and [kkrunchy's filter](https://fgiesen.wordpress.com/2011/01/24/x86-code-compression-in-kkrunchy/).

## Run the tests

`CC=clang python3 test.py` builds the decoder with AddressSanitizer and UndefinedBehaviorSanitizer, with static state and with the caller's, and runs both on the cases below. The second also decodes each case with scratch and output in one buffer:

- round trips of local binaries, partial instructions and random code ranges, checking that the scratch buffer is cleared;
- a version 1 member from the released version 1 writer;
- damaged members, invalid sizes and malformed inner streams, with their checksums recomputed. Every damaged member must get the same verdict from the Python and C readers;
- exact LZMA symbol sequences from `tests/lzma1.py`, covering both sides of the whole-stream rule.

It then decodes several members at once with `tests/threads.c`, under ThreadSanitizer when `CC` is Clang.

It also runs `split.check`, the round trip an embedder can run as it packs: the embedder's own program on the member, here `tests/unpacked.c`, compiled for this machine with `$CC`, or with GCC when `CC` is unset (Clang on Windows), must give back the image and leave the scratch buffer clear.

To test other files, pass them as arguments, writing raw images as `FILE:LO:HI`. On macOS, where programs are Mach-O, pass an x86-64 slice (`lipo -thin x86_64`) with the bounds of its `__text` section. With `CC=cl`, from a Developer Command Prompt, the tests build with MSVC and its AddressSanitizer. MSVC has no UndefinedBehaviorSanitizer.

`CC=clang python3 tests/pack.py` builds the C packer with both sanitizers, plus a liblzma build when liblzma is installed, and checks it against the Python packer. For every input:

- its fields match the Python split byte for byte;
- its opcode dictionary matches `opcodes.encode`'s;
- each packer's members decode with the other's reader;
- the liblzma build's members are identical to the Python packer's, with its own setting and with each option of another;
- both refuse malformed headers with the same messages;
- the `fields` command gives the Python split's fields and dictionary, and `heddle.pack` with `native` gives the Python packer's member.

It takes the same arguments as `test.py`, also supports `CC=cl`, and tries `compare` on the first input. It runs in about 20 seconds.

`python3 tests/mutate.py` first requires `test.py` to pass. It then removes each check from the two readers, one at a time, and requires `test.py` to fail, which shows that every check has its own test. It takes the same arguments as `test.py` and runs the mutations side by side, in about half a minute on a 4-core machine.
