# Heddle in Blood: results

Measured on 2026-12-24 with Blood 0.0.20, from Heddle commit 3cebc70.

- **Correct:** every member is byte for byte the C packer's, and the Blood and C readers gave the same verdict on every damaged member tried. Every check passed.
- **Speed:** the Blood packer takes about a third less time than C's from `bash` upwards, and is level with Rust's. Rust has the same lead over C, which points to how the threads are run rather than to the language. The Blood LZMA decoder is faster than the C one built with gcc on every input, and level or faster than clang's.
- **Memory:** packing peaks at about half of C's on the larger inputs, and up to a quarter above Rust's.
- **Size:** this is where Blood loses. The program is 672 KB against C's 76 KB. The decoder is 6,972 bytes against 4,395 (gcc) or 5,281 (clang), and Blood has no supported way to build it without its runtime and libc.

## Machine and compilers

| | |
|---|---|
| CPU | Intel Xeon at 2.30 GHz (family 6, model 167), 4 cores, one thread each, KVM guest |
| Memory, kernel, system | 16,087 MB, Linux 6.18.44-fc-v5705, Ubuntu 24.04.5 |
| Blood | 0.0.20 (#46d1449e), from its installer (sha256 2e2c0e90…44ab8) |
| `cc`, clang, ld | gcc 13.3.0, clang 18.1.3, GNU ld 2.42 |
| Rust | rustc and cargo 1.97.0 |
| Python, xz | 3.13.18, 5.4.5 |

| Build | Flags |
|---|---|
| C | README.md's: `cc -O2 -DHEDDLE_CHECKED -D_7ZIP_ST pack.c unpack.c unsplit.c lzma/LzmaEnc.c lzma/LzFind.c lzma/Bra86.c` |
| Rust | `cargo build --release --locked --offline`. Its `build.rs` compiles the C with `cc -O2 -std=c11 -fPIC -DHEDDLE_CHECKED -D_7ZIP_ST` |
| Blood | `blood build heddle.main --release`. Blood passes its own code to clang with `-O3 -march=x86-64-v3`, and the C with `-O2 -D_7ZIP_ST -march=x86-64-v3` |
| C matched | The C build with `clang` and `-march=x86-64-v3` added |
| Rust matched | `CC="clang -march=x86-64-v3"`, `RUSTFLAGS="-C target-cpu=x86-64-v3"` |

The LZMA encoder is at `-O2` in all of them, but the documented builds use gcc for any x86-64, and Blood uses clang for AVX2 machines. The two matched builds remove that difference: compare Blood with them to compare languages.

## Inputs

All are Ubuntu 24.04 programs, as installed in `/usr/bin`.

| Input | Package | Bytes | sha256 |
|---|---|---:|---|
| true | coreutils 9.4-3ubuntu6.3 | 26,936 | 8a63c98320173f79e263115e10cefc170155e47d1fd4b5a70e4429d2699cae28 |
| xz | xz-utils 5.6.1+really5.4.5-1ubuntu0.4 | 89,008 | 9e38d1c49a0817d6c73e49b912a99baf88b8880da472289b43d3e2adfb2b522e |
| ls | coreutils 9.4-3ubuntu6.3 | 142,312 | 2726eb35864608ff34969fbf45ef4afcbba95eefed5ce5653c9c0124c4cd26cf |
| bash | bash 5.2.21-2ubuntu4 | 1,446,024 | bc5945feb8bd26203ebfafea5ce1878bb2e32cb8fb50ab7ae395cfb1e1aaaef1 |
| git | git 1:2.43.0-1ubuntu7.5 | 4,066,232 | 2aec6b5c6b431d8d8dee3ef02158dc01547392f57c6255a27c6d77ecacd2308a |
| cmake | cmake 3.28.3-1build7 | 11,796,472 | 1c5227af4edd22d8d689def545e18ee458260c0fd579eba2187967f38817e638 |

## Whole programs

Medians of 15 interleaved rounds after a warm-up round, with the 10th and 90th percentiles in brackets. `unpack` ran three times a round on the inputs under 2 MB. The Rust command only packs, so it has no `unpack` figures. "Blood before" is the first working port.

| Input | Part | C | Rust | Blood | C matched | Rust matched | Blood before |
|---|---|---:|---:|---:|---:|---:|---:|
| true | pack, ms | 21.42 [18.39–24.61] | 16.28 [14.81–17.21] | 17.68 [14.01–20.61] | 21.48 [19.06–25.59] | 15.76 [12.82–16.86] | 19.35 [17.63–22.08] |
| true | pack peak, MB | 7.4 [6.6–8.5] | 4.9 [4.8–5.0] | 5.5 [5.4–5.5] | 7.9 [7.1–9.5] | 4.9 [4.8–5.1] | 5.7 [5.6–5.8] |
| true | unpack, ms | 2.39 [2.12–2.88] | – | 2.93 [2.37–3.35] | 2.59 [2.23–3.03] | – | 2.99 [2.48–3.60] |
| true | unpack peak, MB | 1.7 [1.6–1.7] | – | 2.2 [2.2–2.3] | 1.8 [1.8–1.8] | – | 2.2 [2.1–2.2] |
| xz | pack, ms | 46.73 [41.04–52.69] | 36.72 [33.34–40.53] | 39.76 [33.20–44.12] | 45.68 [40.00–52.86] | 35.92 [28.03–39.68] | 41.01 [33.30–47.67] |
| xz | pack peak, MB | 11.6 [10.7–13.0] | 6.6 [6.3–6.8] | 7.5 [7.3–7.6] | 12.4 [10.5–13.3] | 6.6 [6.5–6.7] | 7.6 [7.5–7.7] |
| xz | unpack, ms | 4.56 [4.14–5.26] | – | 4.42 [4.02–5.42] | 4.16 [3.87–5.01] | – | 4.64 [4.18–5.53] |
| xz | unpack peak, MB | 1.7 [1.7–1.8] | – | 2.3 [2.2–2.4] | 1.8 [1.8–1.9] | – | 2.4 [2.2–2.4] |
| ls | pack, ms | 63.25 [54.01–75.43] | 47.33 [43.32–58.36] | 47.54 [43.67–57.30] | 58.78 [53.14–72.14] | 43.04 [41.47–57.39] | 51.63 [45.22–61.50] |
| ls | pack peak, MB | 15.0 [14.4–15.7] | 7.9 [7.8–8.2] | 9.0 [8.9–9.1] | 14.8 [13.8–17.1] | 8.1 [7.8–8.2] | 9.3 [9.2–9.4] |
| ls | unpack, ms | 6.64 [6.35–8.05] | – | 6.20 [5.84–7.51] | 6.28 [6.08–7.28] | – | 6.31 [5.89–7.87] |
| ls | unpack peak, MB | 1.8 [1.8–1.8] | – | 2.5 [2.5–2.6] | 1.9 [1.9–1.9] | – | 2.5 [2.5–2.5] |
| bash | pack, ms | 807.55 [759.29–1,019.15] | 622.88 [530.19–700.63] | 575.11 [520.31–648.25] | 861.27 [721.86–947.82] | 654.51 [516.65–703.75] | 655.72 [536.04–726.11] |
| bash | pack peak, MB | 94.4 [93.8–97.9] | 39.8 [39.7–39.9] | 42.8 [42.7–44.1] | 94.3 [93.5–96.9] | 39.8 [39.8–39.9] | 48.0 [45.9–48.2] |
| bash | unpack, ms | 48.99 [48.02–59.63] | – | 43.44 [38.64–52.15] | 46.24 [44.93–58.32] | – | 41.68 [40.39–52.42] |
| bash | unpack peak, MB | 4.6 [4.6–4.7] | – | 5.4 [5.4–5.5] | 4.8 [4.7–4.8] | – | 5.4 [5.4–5.4] |
| git | pack, ms | 3,459.62 [3,060.12–3,576.72] | 2,302.37 [2,074.34–2,420.91] | 2,232.45 [2,054.90–2,286.32] | 3,328.32 [3,120.30–3,525.92] | 2,239.72 [1,951.46–2,326.84] | 2,261.39 [2,062.68–2,397.39] |
| git | pack peak, MB | 245.6 [244.5–247.2] | 91.8 [91.7–92.2] | 114.6 [103.3–115.7] | 246.0 [243.6–247.5] | 91.8 [91.8–92.4] | 123.2 [110.7–124.9] |
| git | unpack, ms | 146.41 [130.52–156.87] | – | 113.90 [102.17–138.82] | 140.56 [125.92–159.65] | – | 122.83 [109.08–146.08] |
| git | unpack peak, MB | 10.4 [10.4–10.4] | – | 11.2 [11.1–11.2] | 10.4 [10.4–10.6] | – | 11.1 [11.1–11.1] |
| cmake | pack, ms | 10,791.87 [10,289.71–11,495.85] | 7,197.90 [6,637.23–7,531.46] | 6,704.63 [6,344.42–7,020.37] | 10,244.93 [9,771.15–11,017.65] | 6,886.54 [6,518.67–7,168.52] | 7,007.40 [6,298.17–7,510.39] |
| cmake | pack peak, MB | 509.9 [501.4–517.0] | 230.5 [225.3–236.9] | 277.9 [276.5–283.1] | 512.9 [503.5–518.6] | 231.1 [230.7–235.1] | 327.4 [298.5–335.8] |
| cmake | unpack, ms | 292.96 [269.00–343.47] | – | 242.73 [225.20–282.60] | 275.78 [256.61–323.19] | – | 249.28 [235.98–301.98] |
| cmake | unpack peak, MB | 26.4 [26.4–26.4] | – | 27.0 [27.0–27.1] | 26.4 [26.4–26.5] | – | 27.0 [27.0–27.1] |

What the noise allows:

- **Pack, against C:** Blood is faster, clearly from `bash` up: 0.71, 0.65 and 0.62 of C's time on `bash`, `git` and `cmake`. On the three small programs the ranges overlap. `pack.c` starts a thread for every candidate, up to 43 at once, while the Rust and Blood packers run one per core. That would explain the memory too.
- **Pack, against Rust:** not resolved on any input. The medians are within 12% of each other, matched build or not, and the ranges overlap.
- **Unpack:** Blood has the lower median on `ls`, `bash`, `git` and `cmake`, but the ranges overlap on all of them. On `true` it is about half a millisecond slower, which is start-up: its reader is faster there in process.
- **Before and after:** the pack times are not resolved. The lower peak memory is resolved on `bash` and `cmake`; on `git` the ranges just overlap.

## Each language's own parts

In process, without file reading or start-up, in milliseconds, 15 rounds. `split`, `dictionary`, `unsplit` and `lzma` are the parts, and `reader` is the whole checked decode of the member, checksum included. `lzma` decodes the fields as one stream. The first pass of each process is not counted. Every build's output had the same CRC-32 on every round.

The Rust packer has no reader of its own: it links `unpack.c` and `unsplit.c`, marked "C's" below, so there is no Rust number to give.

| Input | Part | C | Rust | Blood | C matched | Rust matched | Blood before | Blood LTO |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| true | split | 0.060 [0.051–0.094] | 0.033 [0.027–0.051] | 0.038 [0.032–0.058] | 0.054 [0.048–0.085] | 0.036 [0.029–0.057] | 0.075 [0.066–0.112] | 0.036 [0.028–0.057] |
| true | dictionary | 0.099 [0.083–0.143] | 0.115 [0.108–0.180] | 0.082 [0.069–0.126] | 0.087 [0.078–0.125] | 0.115 [0.108–0.182] | 0.083 [0.068–0.130] | 0.081 [0.068–0.125] |
| true | unsplit | 0.048 [0.041–0.068] | C's | 0.032 [0.026–0.049] | 0.058 [0.054–0.095] | C's | 0.064 [0.049–0.086] | 0.030 [0.025–0.044] |
| true | lzma | 0.670 [0.617–0.792] | C's | 0.481 [0.449–0.644] | 0.582 [0.558–0.725] | C's | 0.499 [0.456–0.648] | 0.467 [0.439–0.627] |
| true | reader | 0.797 [0.753–0.971] | C's | 0.582 [0.539–0.762] | 0.694 [0.665–0.899] | C's | 0.599 [0.560–0.788] | 0.561 [0.519–0.735] |
| xz | split | 0.275 [0.251–0.400] | 0.202 [0.157–0.275] | 0.197 [0.171–0.274] | 0.278 [0.242–0.431] | 0.188 [0.158–0.253] | 0.408 [0.304–0.499] | 0.230 [0.166–0.285] |
| xz | dictionary | 0.347 [0.313–0.480] | 0.489 [0.386–0.717] | 0.298 [0.257–0.425] | 0.340 [0.301–0.490] | 0.432 [0.384–0.683] | 0.396 [0.267–0.460] | 0.357 [0.264–0.455] |
| xz | unsplit | 0.226 [0.202–0.299] | C's | 0.179 [0.151–0.235] | 0.254 [0.230–0.408] | C's | 0.325 [0.241–0.386] | 0.189 [0.143–0.241] |
| xz | lzma | 2.132 [2.032–2.548] | C's | 1.659 [1.545–2.121] | 1.963 [1.870–2.411] | C's | 2.017 [1.561–2.169] | 1.968 [1.545–2.151] |
| xz | reader | 2.710 [2.575–3.221] | C's | 2.019 [1.901–2.571] | 2.501 [2.373–3.084] | C's | 2.535 [2.024–2.779] | 2.323 [1.883–2.570] |
| ls | split | 0.569 [0.530–0.808] | 0.421 [0.335–0.556] | 0.409 [0.375–0.577] | 0.544 [0.508–0.794] | 0.377 [0.338–0.496] | 0.668 [0.619–0.900] | 0.411 [0.358–0.560] |
| ls | dictionary | 0.781 [0.740–1.058] | 1.127 [0.840–1.418] | 0.658 [0.622–1.014] | 0.784 [0.717–1.079] | 0.912 [0.837–1.348] | 0.661 [0.627–0.923] | 0.670 [0.614–0.988] |
| ls | unsplit | 0.436 [0.402–0.602] | C's | 0.359 [0.330–0.500] | 0.490 [0.458–0.750] | C's | 0.536 [0.509–0.706] | 0.346 [0.315–0.455] |
| ls | lzma | 3.689 [3.575–4.526] | C's | 2.811 [2.729–3.663] | 3.466 [3.309–4.232] | C's | 2.874 [2.782–3.546] | 2.815 [2.705–3.656] |
| ls | reader | 4.807 [4.639–5.890] | C's | 3.495 [3.412–4.559] | 4.416 [4.311–5.624] | C's | 3.788 [3.654–4.836] | 3.554 [3.353–4.461] |
| bash | split | 8.364 [7.240–10.560] | 5.942 [4.791–6.437] | 5.769 [5.306–7.487] | 7.678 [7.155–9.778] | 5.455 [4.974–7.102] | 9.240 [8.298–12.065] | 5.355 [5.066–6.932] |
| bash | dictionary | 6.594 [5.458–7.713] | 11.222 [7.758–14.799] | 5.862 [5.643–8.395] | 5.704 [5.267–7.097] | 8.042 [7.766–12.481] | 6.207 [5.711–8.414] | 5.821 [5.432–7.928] |
| bash | unsplit | 5.826 [5.081–7.035] | C's | 4.690 [4.370–6.255] | 5.915 [5.707–8.314] | C's | 7.430 [6.463–9.416] | 4.347 [4.142–5.724] |
| bash | lzma | 37.171 [33.731–42.680] | C's | 30.717 [25.950–35.695] | 31.812 [31.157–37.274] | C's | 31.118 [26.168–35.942] | 26.512 [25.468–34.895] |
| bash | reader | 48.598 [45.426–56.580] | C's | 37.141 [33.903–46.047] | 43.099 [42.150–51.560] | C's | 38.492 [36.306–52.132] | 34.356 [33.241–44.548] |
| git | split | 26.225 [23.408–33.233] | 17.076 [14.784–19.548] | 16.987 [16.231–22.512] | 23.744 [22.744–34.918] | 17.041 [15.254–21.078] | 26.702 [25.649–39.044] | 16.689 [15.876–21.781] |
| git | dictionary | 44.532 [40.765–53.151] | 59.322 [53.832–88.748] | 44.954 [42.079–56.872] | 40.780 [37.852–62.117] | 57.700 [52.743–89.526] | 44.143 [42.305–61.549] | 43.819 [41.427–60.298] |
| git | unsplit | 16.526 [15.393–22.060] | C's | 14.066 [13.352–18.085] | 17.990 [17.208–22.192] | C's | 20.367 [19.766–28.287] | 13.130 [12.436–16.642] |
| git | lzma | 99.781 [88.678–114.225] | C's | 74.829 [67.771–94.205] | 85.811 [80.708–106.655] | C's | 70.883 [68.499–92.263] | 71.398 [66.737–90.421] |
| git | reader | 127.320 [123.583–164.245] | C's | 102.605 [91.887–118.734] | 126.538 [113.986–154.273] | C's | 102.485 [99.775–126.092] | 98.582 [90.493–118.022] |
| cmake | split | 68.439 [65.633–91.876] | 42.612 [41.147–54.756] | 49.309 [44.902–59.318] | 65.269 [63.470–68.378] | 42.970 [41.214–46.263] | 74.857 [73.534–84.699] | 43.441 [42.841–55.971] |
| cmake | dictionary | 89.897 [88.779–109.973] | 142.453 [133.043–243.692] | 98.220 [91.242–122.898] | 87.111 [84.676–91.811] | 139.699 [132.233–174.938] | 94.927 [91.027–116.235] | 90.741 [88.673–111.284] |
| cmake | unsplit | 38.465 [37.145–48.599] | C's | 34.165 [33.052–45.336] | 45.790 [44.827–57.579] | C's | 51.982 [50.593–74.473] | 31.073 [30.458–39.134] |
| cmake | lzma | 184.060 [181.237–217.435] | C's | 154.466 [140.035–177.909] | 169.602 [166.395–196.302] | C's | 147.343 [140.261–165.964] | 139.581 [137.248–164.877] |
| cmake | reader | 254.069 [252.077–293.817] | C's | 203.780 [192.349–240.604] | 238.748 [236.676–272.456] | C's | 215.984 [210.439–264.854] | 190.433 [187.353–226.526] |

- **split:** Blood takes 28–37% less time than C, and the ranges overlap with Rust's on every input.
- **dictionary:** close to C: up to 18% ahead on the smaller programs, and up to 13% behind the matched build on `git` and `cmake`. Rust's is the slowest.
- **unsplit:** Blood takes 11–33% less time than C built with gcc.
- **lzma:** Blood takes 16–28% less time than C built with gcc, and 3–19% less than with clang. The `bash` difference with clang is not resolved. A likely reason is that `unpack.c` keeps the range coder in static variables, which suits its size, while the port keeps it in a local. That was not tested.
- **Blood LTO** (`--lto full`) has slightly lower medians in most rows, within the noise. The port's build does not use it.

These were measured one commit before the last change to the packer, which altered only the order the candidates are compressed in (`packer/member.blood`).

## Size

| Whole program, stripped | Bytes | Linking |
|---|---:|---|
| C | 76,008 | dynamic, needs libc.so.6 |
| Rust | 570,880 | dynamic, needs libc.so.6 and libgcc_s.so.1 |
| Blood | 672,376 | dynamic, needs libc.so.6 |
| Blood, `--opt z` | 524,864 | dynamic, needs libc.so.6 |
| C matched | 96,816 | dynamic, needs libc.so.6 |
| Rust matched | 589,840 | dynamic, needs libc.so.6 and libgcc_s.so.1 |

The size is mostly Blood's own library. By symbol, the unstripped build holds 253 KB of runtime, 166 KB of standard library, 84 KB of Heddle, and 73 KB of C and everything else. An empty Blood program is 101,896 bytes.

| Decoder alone, code and read-only data | Bytes |
|---|---:|
| C, gcc, without `HEDDLE_CHECKED` | 2,866 |
| C, clang, without | 3,630 |
| C, gcc, checked | 4,395 |
| C, clang, checked | 5,281 |
| Blood, checked, `--opt z`, runtime replaced by stubs | 6,972 |
| The same with `--opt s` | 10,771 |
| The same with `--opt 2` | 11,338 |
| Rust | has none: it links the C one |

The C flags are `-Os -ffreestanding -fno-asynchronous-unwind-tables`. The Blood figure is for its checked reader, as it has no unchecked one, and is built with `BLOOD_CPU=generic`.

**Blood can't build a freestanding decoder.** What was tried:

1. `blood build heddle.cabi --release --opt z --target x86_64-unknown-none --emit staticlib` gives `error: --staticlib is supported for arm64 Apple and Linux ELF targets only; 'x86_64-unknown-none' is not supported`.
2. The Linux static library, linked with `-nostdlib`, fails with undefined references to `__errno_location _exit _longjmp _setjmp close dprintf free fstat getauxval memcpy mmap munmap open read snprintf syscall write`. The first is ``undefined reference to `_setjmp'``. The wrapper around an exported function pulls in the runtime. Linked statically with libc, a program holding only the decoder has 679,072 bytes of code and read-only data.
3. So `bench/size.py` leaves the wrapper out, calls the reader by its internal symbol, and gives it stubs for four trap functions, `memset` and `memcpy`. That links with no libc and no Blood runtime, and unpacks `ls` correctly. The 6,972 bytes are its functions and tables. A further 776 bytes or so of trap messages are left out. The symbol's name and calling convention are not promised, so this measures the reader but is not a way to embed it.

## What was slow or big, and the fix

| Problem | Cause | Fix | Before | After |
|---|---|---|---:|---:|
| `split` (git) | The packer and reader shared one `walk`, which took a closure. Blood compiled it as one function with an indirect call for every field, and refuses to inline a closure that is called in several places | A walker for each side with direct calls, as in C, and quick paths for 1 and 4 bytes | 26.7 ms | 17.0 ms |
| `unsplit` (git) | The same | The same | 20.4 ms | 14.1 ms |
| Peak memory (cmake) | Large candidates compressed side by side | Largest first, as in Rust | 327 MB | 278 MB |
| Decoder size | `bit` was inlined everywhere even at `--opt z`, and a 32-bit store had four bounds checks | `@inline` in place of `@inline(always)`, which leaves the fast build's function sizes unchanged, and the last byte stored first | 8,265 | 6,972 |

**The gap that remains is size,** and it comes from the language and compiler: the runtime and the standard library in the program, and bounds and overflow checks in the decoder. Blood's peak packing memory is still up to 25% above Rust's (`git`), which was not traced further.

## Correctness

All of these ran on the final code, from the repository's root. No existing test was changed. The new scripts run the repository's own by replacing only the program under test.

| Check | Command | Result |
|---|---|---|
| Members identical to C's, on the six inputs | `parity.py` with those files | pass, 6 of 6 |
| Members identical on `true`, `ls`, `sed`, `xz` | `python3 blood/tests/parity.py` | pass, 4 of 4 |
| `rust/parity.py`'s edge cases and settings | the same | pass, 77 of 77 |
| `rust/parity.py`'s refusals: status, message, output untouched | the same | pass, 11 of 11 |
| Each side reads the other's members and restores the file | the same: the bytes are equal, and both readers unpack each | pass, 81 members in the default run |
| Version 1: `tests/v1.hdl` gives `tests/v1.bin` | the same | pass |
| `fields` and `compare` print the same as C, BCJ2 by 7-Zip 23.01 included | the same | pass, on the six inputs and `sed` |
| `test.py`'s cases on the Blood reader, through `tests/native.c` | `python3 blood/tests/reader.py` | pass, 1,750 of 1,750: 401 accepted, 1,349 refused. 1,748 are `test.py`'s and 2 are new |
| The same with `bash` as the input | the same with `/usr/bin/bash` | pass, 1,756 of 1,756 |
| `tests/pack.py`, against the Python packer | `python3 blood/tests/pack.py` | pass, 72 inputs, and 69 with `bash` as the input |
| C and Blood readers on fuzzed members of all four layouts, checksums made good | `python3 blood/tests/differential.py 20000` | pass, 400,000 of 400,000: 9,968 accepted alike with the same image, 390,032 refused alike |
| Each reader check removed in turn must fail a case | `python3 blood/tests/mutate.py` | pass, 29 of 29 caught |
| The port's unit tests | `cd blood && blood test` | pass, 6 of 6 |
| The repository's own C tests, unchanged | `python3 test.py`, `python3 tests/pack.py` | pass, 1,748 cases and 72 inputs |

The two new reader cases cover checks that `test.py` has no case for: blocks that make less than the fields, and a stream that is not used up. Python and C refuse both.

## Blood itself

**What worked well.** The first complete build gave identical members on every input tried. The guides were enough to write the port from, and most refusals said what to do instead. Bounds and overflow checks stayed on, apart from functions marked `@overflow(wrap)`, and the decoder still beat C. Calling C, passing slices to it and running the candidates in parallel took little code. A full release build takes about 8 seconds.

**What it could not do, or did badly:**

- **No freestanding build,** as above. This matters most for Heddle, whose decoder is meant to be embedded.
- **Closures called in several places can't be inlined:** `rejected block_expand: remove @inline to pass a multi-site stack closure, or factor the call into one place (walk)`. Without `@inline` the code is accepted, and slow, with no warning.
- **C sources must be inside the package:** `'../../rust/lzma.c' is not allowed in 'c_sources': a path stays inside its package, and a flag is a language, macro, warning, optimisation or system-dir flag`. The way round is `packer/c/`, one-line files that `#include` the real ones.
- **C sources are built for AVX2 without saying so.** Blood adds `-march=x86-64-v3` to `c_flags`, so the default program needs a CPU from about 2013 or later. `BLOOD_CPU=generic` turns it off.
- **An `extern service` can't be used in a parallel task** unless it is declared `shareable extern service`: ``rejected service_wiring: `heddle.Sdk` cannot be captured by a `par_map` / parallel task closure because `heddle.Sdk` is not `Shareable` ``. The hint does not give that form, and neither does `blood guide ffi`. The standard library's source does.
- **Array types are awkward:** a length can't be a named constant (`expected literal type size`), and a plain alias is refused (``type Probs` needs a rule after `where`; to wrap a T with no rule, write `struct Probs { raw: T }``).
- **A mutable slice can't be named:** `let to = mut d[a..b]` gives `` `mut` is an ownership keyword; use `r#mut` to name it``, a misleading hint. It can only be passed to a function.
- **Long names:** there are no imports, so the packer spells out `heddle.reader.D32S` each time.
- **`blood profile` needs `perf`** to sample, and Ubuntu's `linux-tools-generic` had to be installed for it. Its size and trap listing works without.
- No compiler crash or wrong code was found.

## Decisions and limits

- The reader's checksum works a bit at a time, as `unpack.c`'s does, so that times and sizes compare. The standard library's faster `std.hash.crc32` is used in the packer only.
- `unsplit` copies the data around the code in one go, where `unsplit.c` moves it a byte at a time.
- `--best` is left out. So is the liblzma build, which `tests/pack.py` reports. The port was built and tested on x86-64 Linux only.
- Clang's AddressSanitizer runtime is not installed here (`cannot find …/libclang_rt.asan_static-x86_64.a`), so the sanitized C tests ran with gcc.
- This is a shared cloud machine, and the ranges show it. Hardware counters were not available.
- 7-Zip and `linux-tools-generic` were installed from Ubuntu for the BCJ2 column and for profiling.

## Reproduce

```sh
curl -fsSLO https://github.com/anomalyco/blood/raw/v0.0.20/tools/install/install.sh
sh install.sh --version 0.0.20 && export PATH="$HOME/.blood/bin:$PATH"
git clone https://github.com/iamkaf/heddle && cd heddle
git checkout 3cebc70eb6411d2094cb5b7f5e48e257e8d46bac && git apply port.patch

(cd blood && blood build heddle.main --release -o heddle && blood test)

S="/usr/bin/true /usr/bin/xz /usr/bin/ls /usr/bin/bash /usr/bin/git /usr/bin/cmake"
python3 blood/tests/parity.py; python3 blood/tests/parity.py $S
python3 blood/tests/reader.py; python3 blood/tests/pack.py
python3 blood/tests/differential.py 20000; python3 blood/tests/mutate.py

python3 blood/bench/bench.py build /tmp/bench
python3 blood/bench/bench.py parts /tmp/bench 15 $S
python3 blood/bench/bench.py whole /tmp/bench 15 $S
python3 blood/bench/size.py
```
