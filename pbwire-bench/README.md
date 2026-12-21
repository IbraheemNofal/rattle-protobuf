# pbwire-bench

A benchmark and differential-testing harness for **protobuf wire-format
decoding**. It exists to compare a future Rattle-written decoder against
Google's own libraries on equal terms.

It contains:

- a precise spec for a schema-less, top-level wire walker ([SPEC.md](SPEC.md)),
  with a plain C reference implementation (`ref/pbwire_walk.h`, about 110 lines);
- a deterministic corpus generator with a realistic schema (`proto/bench.proto`)
  that writes four benchmark corpora, malformed inputs and edge cases;
- benchmarks of the same corpora with Google protobuf C++, upb (Google's C
  kernel behind the Python, PHP and Ruby runtimes), Rust prost and the
  reference, both as full parses and as schema-less walks using each library's
  own low-level reader;
- a differential fuzzer (custom mutator plus libFuzzer, ASan and UBSan) that
  checks the reference against Google's `CodedInputStream`;
- `run_bench.sh`, which builds everything, verifies, fuzzes, benchmarks and
  prints a table. **It accepts extra decoder binaries**, such as the Rattle
  decoder.

## Quick start

    ./run_bench.sh                       # everything (first run builds protobuf, ~3 min)
    ./run_bench.sh rattle=/path/to/bin   # add a decoder to the table (verified first)
    ./run_bench.sh --only-extra rattle=/path/to/bin   # just ref + your decoder
    ./run_bench.sh --quick               # fewer and shorter runs
    fuzz/run_libfuzzer.sh 300            # 5 min of coverage-guided differential fuzzing

You need cmake, ninja, a C/C++ compiler, cargo, python3 (standard library
only) and curl. Linux x86-64 was tested. macOS should work, but pinning is
skipped there because `taskset` does not exist.

An extra decoder must follow the CLI contract in SPEC.md §5:
`decoder ITER < corpus.bin`. `ITER=0` prints one line per message; `ITER>0`
prints the aggregate line, and printing `time_ns=` on stderr is optional.
`examples/fast_walk.c` is a complete example (a hand-optimized C walker). It
prints no timing, so it also exercises the external-timing path.

## Results on the development machine (baseline only)

**Caveat:** this is a 4-vCPU cloud VM ("Intel Xeon Processor @ 2.30GHz",
virtualized, unknown turbo or frequency behavior, shared host), Linux 6.18,
gcc 13.3 `-O2 -march=native`, rustc 1.97 `-C target-cpu=native`, fat LTO.
Each cell is the median of 5 runs of about 0.4 s, single thread, pinned with
`taskset -c 2`. Every corpus is about 8.4 MB, so it fits in cache. The numbers
are a baseline for relative comparison on the same machine, not absolute
claims. Run-to-run spread is usually under 5%, but reaches about 30% on the
"large" walk cells, where a pass takes only about 0.4 ms.

Corpora: **small** has 172,735 messages averaging 49 B, **medium** 10,413
averaging 806 B, **large** 130 averaging 64.7 KB, and **varint** 10,710
averaging 783 B, all unpacked repeated varints of 1 to 10 bytes. MB/s means
10^6 payload bytes per second.

### Schema-less top-level walks (same work as SPEC.md; apples-to-apples)

| decoder                                 | small MB/s | small ns/msg | medium MB/s | medium ns/msg | large MB/s | large ns/msg | varint MB/s | varint ns/msg |
|-----------------------------------------|-----------:|-------------:|------------:|--------------:|-----------:|-------------:|------------:|--------------:|
| pbwire_ref (C reference walker)         | 1760 | 27.6 | 5941 | 135.6 | 20074 | 3224 | 514 | 1523 |
| C++ `CodedInputStream` walk (Google semantics) | 1475 | 32.9 | 6069 | 132.8 | 22590 | 2864 | 444 | 1764 |
| C++ `CodedInputStream` walk + SPEC checks | 1419 | 34.2 | 5044 | 159.7 | 14947 | 4329 | 433 | 1809 |
| upb wire-reader walk (`upb_WireReader_*`) | 1978 | 24.6 | 6484 | 124.3 | 18493 | 3499 | 529 | 1482 |
| prost `decode_varint` walk              | 1580 | 30.7 | 4895 | 164.6 | 17166 | 3769 | 500 | 1567 |
| examples/fast_walk (extra-decoder demo) | 1803 | 26.9 | 6856 | 117.5 | 18125 | 3570 | 553 | 1415 |

### Full schema-aware parse into generated messages

These rows do much more work than a walk: they decode nested messages,
validate UTF-8 and allocate. They are not comparable to the walk rows.

| decoder                          | small MB/s | small ns/msg | medium MB/s | medium ns/msg | large MB/s | large ns/msg | varint MB/s | varint ns/msg |
|----------------------------------|-----------:|-------------:|------------:|--------------:|-----------:|-------------:|------------:|--------------:|
| C++ full parse (reused message)  | 815 | 59.6 | 820 | 983 | 939 | 68943 | 653 | 1199 |
| C++ full parse (fresh arena per message) | 424 | 114.5 | 506 | 1591 | 672 | 96355 | 460 | 1703 |
| upb full parse (fresh arena per message) | 550 | 88.4 | 624 | 1292 | 697 | 92846 | 300 | 2614 |
| prost full decode (new message)  | 616 | 78.9 | 373 | 2158 | 397 | 163019 | 277 | 2824 |
| prost merge (reused message)     | 753 | 64.5 | 492 | 1637 | 452 | 143032 | 389 | 2014 |

All rows passed verification. Every walker's aggregate result matched
`pbwire_ref` on every corpus, and every full parse accepted every message.

### What the numbers say (and what they don't)

- **varint is the corpus that matters for a walker.** On small, medium and large
  the walk spends its time skipping length-delimited payloads it never reads,
  so the multi-GB/s figures mostly measure loop overhead and pointer bumps. The
  varint corpus is about 175 tag+varint pairs per message with
  unpredictable lengths. There, every walker runs at about 8 ns/field (430 to
  550 MB/s), limited by branch mispredictions in byte-at-a-time varint
  decoding.
- **Google's C++ full parse beats every walker on varint** (653 MB/s against at
  most 553 MB/s), even though it does more work. Its table-driven parser has
  a tight loop for runs of the same repeated field and a branch-light varint
  decoder. That is the clearest target for a Rattle decoder: a walker with
  branchless or SIMD varint decoding should clear 653 MB/s, and anything below
  about 550 MB/s is slower than straightforward C.
- On **small** messages, per-message overhead dominates (25 to 35 ns/msg). upb's
  `EpsCopyInputStream` design (one bounds check per field, 16 bytes of slop)
  is the fastest Google-provided walker.
- Adding the stricter SPEC checks to `CodedInputStream` costs about 2% to 35%,
  because it needs extra position bookkeeping on every varint.

## Layout

| path | what |
|------|------|
| `SPEC.md` | exact walker semantics, output format, decoder CLI contract, test vectors |
| `ref/pbwire_walk.h`, `ref/pbwire_ref.c` | reference walker (header-only core) and its CLI |
| `common/harness.h` | corpus loading and timing shared by the C/C++ benches |
| `proto/bench.proto` | schema: `Record` (all scalar kinds, zigzag, fixed, double/float, strings, bytes, nested `Inner`, repeated and packed fields, a 2-byte tag) and `VarintHeavy` |
| `gen/gen_corpus.py` | deterministic generator (hand-written encoder, no protobuf dependency) |
| `cpp/bench_cpp.cc`, `cpp/cis_walk.h` | Google C++: full parse (reused or arena), `CodedInputStream` walks, round-trip check |
| `upb/bench_upb.c`, `upb/upb_walk.h` | upb: generated-code parse, wire-reader walk |
| `rust/` | prost 0.14.6: decode, merge, `decode_varint` walk |
| `fuzz/diff_fuzz.cc` | differential fuzzer (custom mutator); `--dump` writes the cases as a corpus |
| `fuzz/libfuzzer_diff.cc`, `fuzz/run_libfuzzer.sh` | libFuzzer + ASan + UBSan target |
| `examples/fast_walk.c` | example extra decoder (optimized C), the bar to beat |
| `bench/run.py` | verification, timing and table driver (called by `run_bench.sh`) |
| `results/` | raw log of the run reported above |
| `corpus/` | small checked-in corpora: `edge`, `malformed` (with labels and expected outputs) and 64 KB samples of each benchmark corpus. The full benchmark corpora are generated into `build/corpus/` |

## Verification and fuzzing

Corpus check: every generated message parses with Google C++ and re-serializes
byte-for-byte identical (`bench_cpp 0 roundtrip`). This holds for all 194,000
messages, which confirms the hand-written generator emits canonical encoding.

Differential fuzz (`diff_fuzz`): each case runs through four walkers.

| walker | semantics | expected |
|--------|-----------|----------|
| `pbwire_ref` | SPEC | the oracle |
| `cis_walk(strict)` | Google `CodedInputStream` for decoding, plus SPEC checks | must equal ref exactly |
| `cis_walk(google)` | `ReadTag`/`ReadVarint64`/`ReadVarintSizeAsInt`/`Skip` | divergences classified |
| `upb_walk` | `upb_WireReader_*` + `upb_EpsCopyInputStream` | divergences classified |

Inputs are random bytes, structured random fields biased toward corner cases
(non-canonical, 10-byte and 11-byte varints, huge lengths, field numbers 0,
2^29-1 and above 2^29, all 8 wire types), and mutations or splices of corpus
messages. Each case is copied into an exact-size heap buffer.

Results:

- `diff_fuzz --cases 10000000`: **0 mismatches** between the reference and the
  strict `CodedInputStream` walker. 2.15M of the cases were accepted; the
  rejections cover every error class, each between 191k and 3.2M times.
- libFuzzer (coverage-guided, ASan + UBSan on the reference): **111.6M
  executions in 5 minutes, plus 70.5M in an earlier 3-minute run, with 0
  mismatches and 0 sanitizer reports.**
- prost walk and fast_walk: 0 differences from the reference on edge,
  malformed and 100,000 dumped fuzz cases. 300,000 more cases were checked
  separately for prost.
- No bug was found in the reference. It did not need fixing.

### Divergences: Google's readers vs SPEC (expected, by design)

| class | example (hex) | count in 10M cases | behavior |
|-------|---------------|-------------------:|----------|
| Tag value > 0xFFFFFFFF | `f8 b0 80 80 10 7f` | 93,686 | C++ `ReadTag()` keeps the low 32 bits and accepts. upb rejects, as SPEC does. |
| 10th varint byte 0x02 to 0x7F | `08 ff bf ff ff ff ff ff ff ff 7f` | 33,227 (C++) / 27,819 (upb) | C++ `ReadVarint64` and upb `ReadVarint` accept and drop bits 64 and above. SPEC rejects. prost rejects too. |
| Tag encoded in 6 to 10 bytes (non-canonical) | `e2 80 80 80 80 00 00` | 20,831 | upb `ReadTag` rejects (5-byte limit). SPEC and C++ accept. |

No other class of disagreement appeared: none for truncation, length past end,
field 0, wire types, or output values. So for inputs a correct encoder can
produce, all walkers agree. The strict-variant row in the table shows what the
SPEC checks cost when added to Google's reader.

## Pinned dependencies and how they are fetched

- **Google protobuf C++ and upb 27.2**, with the abseil-cpp and utf8_range
  vendored in that tree. Source comes from the crates.io package
  `protobuf-src 2.1.1+27.1` (sha256 `6217c350...bfc40`, checked by the
  script). That package contains the full protobuf source tree; `protoc
  --version` reports 27.2. It is built once with CMake into `deps/install`,
  which takes 2.5 minutes on 4 cores. crates.io was used because GitHub release
  downloads were blocked from the build sandbox. The upb code is the
  same-version upb that this protobuf release ships; Python wheels of that
  era used the same kernel. upb's optional "fasttable" parser is not enabled
  (it is opt-in and not part of the CMake build), so upb numbers are its
  default MiniTable decoder.
- **prost 0.14.6** and prost-build 0.14.6 from crates.io; types are generated
  with the protoc above.
- Set `PROTOBUF_PREFIX` to use another install. It must include libupb and the
  `protoc-gen-upb*` plugins, and `deps/protobuf-27.1` must exist for upb
  headers.

## Things that didn't work or are limited

- GitHub (releases and API) is blocked from the sandbox where this was built.
  The pinned protobuf source therefore comes from crates.io (see above). The
  newest protobuf available that way is 27.x, from mid-2024. Ubuntu 24.04
  packages are even older (protobuf 3.21; libupb is a 2020 snapshot).
- The CMake install of protobuf 27.2 omits `upb/wire/internal/reader.h`, which
  the public `upb/wire/reader.h` includes. upb targets therefore include headers
  from the source tree.
- The libFuzzer target needed `libclang-rt-18-dev`, which was installed with apt.
  Protobuf itself is not sanitizer-instrumented. Coverage feedback covers only
  the reference and the inlined `CodedInputStream` walker.
- Timing runs inside a VM. CPU frequency and noisy neighbors are not under
  control, so cross-machine comparisons are meaningless. Re-run everything on
  the target machine, such as a 32 GB Ubuntu desktop or an M3 Mac; there,
  `--cpu none` is implied because `taskset` is absent.
- Corpora are 8 MB and sit in cache. Use `--scale 8` for a memory-bound test.
