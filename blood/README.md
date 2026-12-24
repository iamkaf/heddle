# Heddle in Blood

The packer, the checked reader and the command, ported to [Blood](https://github.com/anomalyco/blood) 0.0.20. Its members are byte for byte the C packer's. [RESULTS.md](RESULTS.md) has the checks that show it and the measurements against C and Rust.

| Folder | What it holds |
|---|---|
| `reader/` | The checked reader: `unpack.c` and `unsplit.c`, in Blood. No allocation, no capabilities and no C |
| `packer/` | The field split, opcode dictionary, block search, framing and command of `pack.c` |
| `packer/c/` | One-line files that include the repository's LZMA encoder, `Bra86.c` and the Rust packer's shim, since a Blood package may only build C files inside its own folder |
| `cabi/` | The reader as a C library, with `heddle.h`'s `heddle_decode`, for the repository's own tests |
| `tests/` | The repository's tests, pointed at the port |
| `bench/` | The benchmarks |

## Build

Blood 0.0.20 and Clang 16 or newer, on x86-64 Linux. Run these in this folder:

```sh
blood build heddle.main --release -o heddle
./heddle pack /usr/bin/ls ls.hdl
./heddle unpack ls.hdl ls.out
```

Commands, options, messages and exit statuses are the C packer's. Blood targets x86-64-v3 (AVX2) unless `BLOOD_CPU=generic` is set.

## Test

From the repository's root, with a C compiler and Python 3.9 or newer:

```sh
(cd blood && blood test)
python3 blood/tests/parity.py         # rust/parity.py against the C packer, and each side reading the other's members
python3 blood/tests/reader.py         # test.py's cases on the Blood reader
python3 blood/tests/pack.py           # tests/pack.py on the Blood packer
python3 blood/tests/differential.py   # fuzzes the C and Blood readers side by side
python3 blood/tests/mutate.py         # removes each of the reader's checks, and requires the cases to notice
```

## Measure

```sh
python3 blood/bench/bench.py build /tmp/bench
python3 blood/bench/bench.py parts /tmp/bench 15 /usr/bin/true /usr/bin/ls
python3 blood/bench/bench.py whole /tmp/bench 15 /usr/bin/true /usr/bin/ls
python3 blood/bench/size.py
```
