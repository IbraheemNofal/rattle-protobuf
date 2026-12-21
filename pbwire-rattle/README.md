# pbwire-rattle: a verified protobuf wire-format reader in Rattle

> **Status: proved.** With Rattle at commit `3237c14`, `bazel build //pbwire //bench:bench //bench:bench.o3`
> passes: every contract below checks. See [../RESULTS.md](../RESULTS.md) for the build, the
> planted-bug checks and the benchmark.

`pbwire` reads the protobuf wire format from a byte slice with a cursor: varints, zigzag,
fixed32/64, tags, length-delimited payloads, groups, and a `walk` over a message's top-level
fields. The aim is a small, security-relevant parser whose memory safety and termination are
**proved** for every input, and whose speed can be measured against Google's own parsers.

## Layout

| Path | What it holds |
|---|---|
| `MODULE.bazel`, `.bazelrc`, `.bazelversion` | A Bazel module of its own, modeled on `rattle/tests/outside` |
| `pbwire/src/lib.rt` | The library and its contracts (plain Rattle, `#![total]`) |
| `pbwire/specs/Lib.antt` | What the contracts mean: `varint_value`, `unzigzag` |
| `pbwire/proofs/Invariants.antt` | Loop invariants and termination measures |
| `pbwire/proofs/Varint.antt` | Lemmas for `read_varint`'s functional spec |
| `pbwire/proofs/Lib.antt` | The default tactic's rule set |
| `bench/src/main.rs` | Benchmark driver, in Rattle's Rust dialect (proved memory-safe, no contract) |
| `tools/strip_contracts.py`, `tools/rustcheck/build.sh` | Build the same source with rustc to test the logic (proves nothing) |

## The library

All functions take `buf: &[u8]` and, where they read, `pos: &mut usize`. Errors are values of
`DecodeError`; nothing panics.

| Function | Does |
|---|---|
| `read_varint(buf, pos) -> Result<u64, _>` | Base-128 varint, at most 10 bytes |
| `read_fixed32`, `read_fixed64` | Little-endian `u32` / `u64` |
| `zigzag32(u32) -> i32`, `zigzag64(u64) -> i64` | Zigzag decoding |
| `decode_key(u64) -> Result<Tag, _>` | Splits a key into field number and wire type, and checks both |
| `read_tag(buf, pos) -> Result<Tag, _>` | `read_varint` then `decode_key` |
| `read_len(buf, pos) -> Result<usize, _>` | Reads a length, checks it against what is left, steps over the payload, returns its length `n` |
| `read_bytes(buf, pos) -> Result<&[u8], _>` | The same, returning the payload as a sub-slice |
| `skip_group(buf, pos, field)` | Skips to the matching END_GROUP, nested groups included (max 100 open) |
| `skip_field(buf, pos, tag)` | Skips one value of any wire type |
| `walk(buf) -> Result<Summary, _>` | Walks a whole message's top-level fields |

### Exact semantics

`walk` and `bench` follow `../pbwire-bench/SPEC.md` exactly (sections 3 to 5): varints of at
most 10 bytes with the 10th byte 0 or 1, tags must fit in 32 bits with field number > 0, wire
types 3, 4, 6 and 7 rejected, LEN checked against the bytes left, and the output formats and
`bench ITER < corpus.bin` command line of section 5. `skip_group`/`skip_field` support groups
for other callers, but `walk` rejects them (`GroupInWalk`).

Divergences from Google's own readers (from the 10M-case fuzz in `../pbwire-bench`): Google's
C++ `CodedInputStream` keeps the low 32 bits of a tag over 0xFFFFFFFF, and both it and upb drop
bits from a 10th varint byte of 0x02 to 0x7F; pbwire rejects both, as prost does. upb rejects
tags longer than 5 bytes; pbwire accepts them.

## What is proved, and what is trusted

If `bazel build //pbwire` passes, AnTT has checked, for **every** input:

- **Memory safety and no panics.** No out-of-bounds index or slice, no integer overflow or underflow,
  no failing cast, in every function (`#![total]` is the crate's default).
- **Termination.** Every loop has a measure (`proofs/Invariants.antt`); `walk` and `skip_group`
  shrink `buf.len() - pos` on each turn, and `read_varint` runs at most 9 turns.
- **The cursor.** Each reader requires `pos ≤ buf.len()` and ensures `pos.old ≤ pos.new ≤ buf.len()`
  (`within`), and on success moves forward (`progress`): by exactly 4 or 8 for the fixed reads, by
  1..10 for a varint, by more than `n` for `read_len`'s payload of `n`.
- **`read_varint`'s meaning** (`value`, `stops`, `continues`): on `Ok(v)`, the bytes
  `pos.old .. pos.new` are one whole varint (every byte but the last has its high bit set, the last
  hasn't) and `v` is `Σ (byte_k mod 128) · 2^(7k)` over them (`specs.varint_value`).
- **Zigzag's meaning**: `result ≡ unzigzag n`.

Not proved:

- **`walk`'s summary.** Its contract is only `#[total]`; that `fields`, `xor` and `bytes` mean what
  SPEC.md says is tested against the benchmark's reference walker, not proved.
- **Error cases.** No contract says *when* a function fails. A function that always returned `Err`
  would meet every contract here. (`decode_key`'s checks, `TooDeep`, `GroupMismatch` are tested only.)
- **The fixed reads' values** (they come from `u32/u64::from_le_bytes`, whose library contract
  states the value, but no clause here repeats it).
- **`bench`** is in the Rust dialect: Rattle proves it memory safe, but overflow there would abort,
  and it promises nothing about what it prints.

Trusted (from `rattle/docs/THREAT_MODEL.md`): the AnTT checker, Rattle's front end (source to MIR),
the model of x86-64 and Linux under the backend's theorem, the library's contracts, and that the
specs in `pbwire/specs/Lib.antt` say what you think they say. Read those 12 lines.

## Commands

From the Rattle docs (`rattle/README.md`, `docs/GUIDE.md`, `docs/REFERENCE.md`, `tests/outside`).

**0. Once: build Rattle** (x86-64 Linux with AVX2, 32 GiB RAM, ~4-6 h, rustup, Bazelisk as `bazel`):

```sh
git clone <rattle repo> rattle           # so that ../rattle/rattle is beside this folder
cd rattle/rattle
(cd ../antt && rustup target add x86_64-unknown-linux-musl)
./bootstrap.sh                            # result: build/rattle
echo hello | bazel run //tests/programs/cat   # smoke test; first build checks the library (~5 min)
```

If the checkout isn't at `../rattle`, edit the path in `MODULE.bazel` and `.bazelrc`. Both must name
the `rattle/` folder that holds Rattle's own `MODULE.bazel`.

**1. Check the module is wired up** (from this folder):

```sh
bazel build --nobuild //pbwire //bench:bench
```

**2. Iterate on proofs** (fast, incremental, gives no verdict):

```sh
bazel run //pbwire:pbwire.dev
bazel run //pbwire:pbwire.dev -- --only read_varint
bazel run //pbwire:pbwire.dev 2>&1 | grep -E '^error|^    goal'   # just the open goals
```

**3. Prove** (the build fails unless every proof checks; a pass prints nothing about proofs):

```sh
bazel build //pbwire
bazel build //bench:bench //bench:bench.o3
```

**4. Run before proofs pass** (no guarantees at all):

```sh
bazel build //bench:bench.unproved
```

**5. Benchmark and check against the reference:**

```sh
cd ../pbwire-bench
./run_bench.sh rattle_o3=../pbwire-rattle/bazel-bin/bench/bench.o3 \
               rustc_same_source=../pbwire-rattle/tools/rustcheck/out/bench_rustc
```

`run_bench.sh` first checks each extra decoder against the reference (edge, malformed and 100,000
fuzz messages), then times it next to Google's C++ protobuf, upb and prost. The
`rustc_same_source` row is the identical source built by rustc with its bounds checks, which is
the cleanest way to see what Rattle's proofs buy in speed.

(`bazel-bin/PACKAGE/NAME` is a copy of `NAME.verdict`, the last *successful* build's executable;
go by Bazel's exit status, not by whether the file exists.)

**6. Make sure the proofs aren't vacuous** (the skill's advice: break the body and see it fail):
e.g. change `if i >= left` to `if i > left` in `read_varint` (expect an `in_bounds` goal to stay
open), or drop `if last > 1 { .. }` (expect the shift/`value` goals to fail), or use
`shift += 8` (expect `value` to fail).

For a speed comparison with Google, a C++ harness over the same frames should use upb
(`upb_Decode` into an empty message, so everything is an unknown field) or `CodedInputStream` +
`WireFormatLite::SkipField`, apply the semantics above, and print the same line. It isn't
included here.

## How the proofs went

Everything above checked on the first full run. Given the loop invariants in
`proofs/Invariants.antt` and the lemmas in `proofs/Varint.antt` (written by hand, then added to the
rule set in `proofs/Lib.antt`), Rattle's default tactic closed every goal, including
`read_varint`'s functional ones. No goal needed a hand-written answer. Bugs planted on purpose were
rejected (see [../RESULTS.md](../RESULTS.md)).
