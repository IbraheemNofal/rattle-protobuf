# rattle-protobuf

A protobuf wire-format decoder written in [Rattle](https://github.com/anthropics/rattle), Anthropic's
research-preview language for verified systems programming. The proofs say that for **every
possible input** it never reads out of bounds, never panics or overflows, and always terminates.
It's benchmarked against Google's protobuf C++, Google's upb and Rust's prost on the same machine.

## Why

AI has made writing code much faster. Checking that code does what it should hasn't sped up nearly
as much. Rattle's bet is that machine-checked proofs can close that gap: you write
`requires`/`ensures` contracts, an AI helps write the proofs, and the compiler refuses to build until
the proofs check. The backend's proof reaches x86 machine code, but against a model of x86 and Linux
that is tested, not proved, and Rattle's front end is trusted too (see the trusted base below). This repo tries that on a small,
security-relevant piece of real infrastructure: parsing untrusted protobuf bytes.

## Results (one machine: Ryzen 7 7700, Ubuntu 22.04)

- **Building Rattle:** the compiler bootstrapped in 1 h 55 min (Rattle's README says 4 to 6 h on
  12 cores). The last two self-builds were byte-identical.
- **Proofs:** every contract in `pbwire/src/lib.rt` checks. Given the loop invariants and lemmas in
  `pbwire/proofs/`, Rattle's default tactic closed every goal. That includes `read_varint`'s full functional spec: the bytes read are
  exactly one varint, and the result is its value. Bugs planted on purpose were all rejected.
- **Speed:** on a schema-less walk over the top-level fields (MB/s, higher is better):

| decoder | small (49 B) | medium (806 B) | large (64.7 KB) | varint-heavy |
|---|---:|---:|---:|---:|
| **Rattle, proved, O3** (tuned) | **3425** | **14195** | **60356** | **983** |
| Google upb wire reader | 3092 | 13368 | 56452 | 919 |
| Google C++ `CodedInputStream` | 2184 | 10379 | 45163 | 732 |
| Rust prost `decode_varint` walk | 2313 | 9019 | 42222 | 753 |
| same Rattle source compiled by rustc | 1341 | 4630 | 22478 | 605 |

How to read these numbers:
- Rattle is 1.3 to 1.6x Google's C++ `CodedInputStream` reader, 1.3 to 1.6x prost, and 1.6 to 3.1x
  the *identical source* built by rustc. That rustc gap is **not** mainly the cost of runtime
  checks: the rustc build already has overflow checks off (rustc's default at `-O3`), and in a
  test on a cloud VM, a build with every bounds check removed moved by only about 10% either way.
  A plain C walker (`pbwire_ref`, no proofs) is also 1.4 to 2.3x the rustc build, and Rattle is 1.1
  to 1.3x that C walker. The gap is mostly how rustc compiles this particular code.
- On medium and large, most of each message is length-delimited payload that a walk steps over
  without reading, so MB/s there mostly measures per-field cost, not bytes decoded.
- Google's code is protobuf 27.2 (C++ `io::CodedInputStream` and upb's wire reader, from the same
  release), built at -O2 by the harness. Rebuilding it at -O3 barely moved its numbers.
- Against upb it's **on par** (nominally 1.06 to 1.11x). Identical machine code placed 16 bytes apart ran up to 20% apart on
  this CPU. The Rattle rows are medians over 12 code placements, but the rivals weren't
  re-measured that way, so a few-percent lead isn't meaningful.
- This is a **walk**, not a full parse into generated messages. Google's schema-aware C++ parse is
  still faster on varint-heavy data (about 1,021 MB/s).
- Every decoder's output was checked against a reference walker on edge cases, malformed inputs and
  100,000 fuzz cases. The reference agreed with Google's `CodedInputStream` (plus the SPEC checks) on
  1,000,000 differential fuzz cases on this machine, and on 10,000,000 in an earlier cloud run
  ([pbwire-bench/results](pbwire-bench/results/cloud-vm-4core-2026-12-19.txt)).

Full details, including the optimization rounds and what didn't work: [RESULTS.md](RESULTS.md).

## Proofs vs. unit tests

Tests check the inputs someone thought to write. A Rattle proof covers *all* inputs, and the build
fails if it doesn't hold. But a proof only covers what the contract says. Here, memory safety,
termination and varint decoding are proved. The summary values that `walk` returns, and *when* it
rejects input, are covered by fuzzing against a reference instead. The trusted base, which includes
Rattle's frontend, the AnTT proof checker and its model of x86/Linux, is listed in Rattle's
[threat model](https://github.com/anthropics/rattle/blob/main/rattle/docs/THREAT_MODEL.md).

## Layout

| Path | What |
|---|---|
| `pbwire-rattle/` | The decoder (`pbwire/src/lib.rt`), its specs and proofs (`pbwire/specs`, `pbwire/proofs`), and the benchmark driver |
| `pbwire-bench/` | Benchmark and differential-fuzz harness, the reference walker, and [SPEC.md](pbwire-bench/SPEC.md) (the exact semantics every decoder must match) |
| `setup_desktop.sh` | One script for an x86-64 Linux box: installs tools, adds swap, bootstraps Rattle, proves and benchmarks |
| `RESULTS.md` | Full results |

## Reproduce

You need x86-64 Linux with AVX2, about 32 GB of RAM (the script adds swap if you're short), and
about 45 GB of free disk.

```sh
git clone https://github.com/IbraheemNofal/rattle-protobuf && cd rattle-protobuf
screen -S rattle ./setup_desktop.sh      # resumable; re-run to continue after a failure
```

It clones Rattle at the commit this was tested with (`3237c14`), builds it, proves `pbwire`, and
runs `pbwire-bench/run_bench.sh` with the Rattle binary included.

## Status

Rattle is an unmaintained research preview, and this is an experiment, not a production protobuf
library. The tuned version of the decoder (rounds 2 and 3 in RESULTS.md) is being synced from the
benchmark machine. Until then, `pbwire/src/lib.rt` is the round 1 version (fully proved, roughly 10 to
20% slower than the tuned version).

Licensed under Apache 2.0.
