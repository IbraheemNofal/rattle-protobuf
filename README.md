# rattle-protobuf

A protobuf wire-format decoder written in [Rattle](https://github.com/anthropics/rattle), Anthropic's
research-preview language for verified systems programming. Its proofs show that for **every
possible input** it never reads out of bounds, never panics or overflows, and always terminates.
It's benchmarked against Google's protobuf C++, Google's upb and Rust's prost.

## Why

AI has made writing code much faster, but checking that the code is right hasn't kept pace.
Rattle's bet is machine-checked proofs: you write `requires`/`ensures` contracts, an AI helps with
the proofs, and the compiler won't build until they check. This repo tries that on a small,
security-relevant job: parsing untrusted protobuf bytes.

## Results

One machine: Ryzen 7 7700, Ubuntu 22.04.

- **Build:** Rattle's compiler bootstrapped in 1 h 55 min (its README says 4 to 6 h on 12 cores).
- **Proofs:** every contract in `pbwire/src/lib.rt` checks, including `read_varint`'s full
  functional spec. Bugs planted on purpose were all rejected.
- **Speed:** schema-less walk over a message's top-level fields, MB/s:

| decoder | small | medium | large | varint-heavy |
|---|---:|---:|---:|---:|
| **Rattle (proved)** | **3425** | **14195** | **60356** | **983** |
| Google upb wire reader | 3092 | 13368 | 56452 | 919 |
| Google C++ `CodedInputStream` | 2184 | 10379 | 45163 | 732 |
| Rust prost | 2313 | 9019 | 42222 | 753 |
| same source, built by rustc | 1341 | 4630 | 22478 | 605 |

- **1.3 to 1.6x** Google's C++ `CodedInputStream` and prost, and **on par** with upb. Code
  placement alone moved timings by up to 20% on this CPU, so a few percent is noise.
- This is a **walk, not a full parse** into generated messages. Google's full C++ parse is still
  faster on varint-heavy data.
- The rustc gap is mostly how rustc compiles this code, not runtime checks that proofs removed.
  Rattle is 1.1 to 1.3x a plain C walker with no proofs.
- Every decoder matched a reference walker on edge cases, malformed inputs and 100,000 fuzz cases.

Details, raw logs and the optimization rounds: [RESULTS.md](RESULTS.md).

## Proofs vs. unit tests

Tests cover the inputs someone thought of. A proof covers *all* inputs, but only for what the
contract states. Here memory safety, termination and varint decoding are proved, while `walk`'s
summary values and when it rejects input are covered by fuzzing. Rattle's front end, the AnTT
proof checker and its model of x86/Linux are trusted, not proved (see Rattle's
[threat model](https://github.com/anthropics/rattle/blob/main/rattle/docs/THREAT_MODEL.md)).

## Layout

| Path | What |
|---|---|
| `pbwire-rattle/` | The decoder, its contracts, specs and proofs, and the benchmark driver |
| `pbwire-bench/` | Benchmark and fuzz harness, reference walker, [SPEC.md](pbwire-bench/SPEC.md) |
| `setup_desktop.sh` | Installs tools, bootstraps Rattle, proves and benchmarks |
| `RESULTS.md` | Full results |

## Reproduce

Needs x86-64 Linux with AVX2, about 32 GB of RAM (the script adds swap if short) and 45 GB of disk.

```sh
git clone https://github.com/IbraheemNofal/rattle-protobuf && cd rattle-protobuf
screen -S rattle ./setup_desktop.sh   # resumable
```

## Status

Rattle is an unmaintained research preview. This is an experiment, not a production library.
The tuned decoder behind the table is being synced from the benchmark machine; until then
`lib.rt` is the earlier, fully proved round 1 version.

Apache 2.0.
