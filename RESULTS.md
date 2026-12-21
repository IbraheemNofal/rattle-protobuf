# pbwire-rattle: results (2026-12-19, one desktop machine)

Machine: Ryzen 7 7700 (8 cores / 16 threads, Zen 4), 30 GiB RAM + swap, Ubuntu 22.04.
Every number below was measured on this one machine, single thread, pinned to CPU 2, median of
5 runs (CPU governor: `powersave`, left as is).

## Build

- Rattle at commit `3237c14`, bootstrapped in **115 minutes** (README quotes 4-6 h on 12 cores).
  Stages 4 and 5 byte-identical. Swap never used.

## What is proved

`bazel build //pbwire //bench:bench //bench:bench.o3` passes: **every clause in `pbwire/src/lib.rt`
checks, with no hand proofs and nothing dropped or weakened.** For every input:

- memory safety and no panics/overflow in every function (`#![total]`), and termination;
- the cursor clauses (`within`, `progress`) of every reader;
- `read_varint`'s full functional spec (`value`, `stops`, `continues`): the bytes consumed are
  exactly one varint and the result is its number (`specs.varint_value`);
- zigzag32/64 equal `specs.unzigzag`;
- the bench driver is proved memory safe.

Not proved (by design): `walk`'s summary values, when errors occur, the fixed reads' values.
These are covered by testing instead.

**Non-vacuity check (planted bugs, each rejected by the prover, then reverted):**
1. `if i >= left` -> `if i > left` in read_varint: `in_bounds-buf` open.
2. `shift += 7` -> `shift += 8`: `groups-preserved` open.
3. Removing the 10th-byte `last > 1` check: `value`/`stops` goals open.
4. (After optimization) fast loop `shift < 63` -> `shift < 70`: `fast-preserved`, `fast-smaller`, `value` open.

**Testing:** the proved binary's output equals the C reference walker on 21 edge cases, 49 malformed
inputs and 100,000 fuzz messages (0 differ); Google C++ round-trips all corpora; reference vs strict
`CodedInputStream` agree on 1,000,000 differential fuzz cases.

## Benchmark: schema-less top-level walk (same work for every row), MB/s, higher is better

| decoder | small (49 B) | medium (806 B) | large (64.7 KB) | varint-heavy |
|---|---:|---:|---:|---:|
| **Rattle, proved, O3 (optimized)** | **3251** | 12668 | 55182 | **973** |
| Rattle, proved, O3 (before optimization) | 3103 | 12737 | 52702 | 940 |
| upb wire reader | 3184 | **13419** | **56676** | 917 |
| C reference walker (`pbwire_ref`) | 2664 | 10777 | 45856 | 887 |
| prost `decode_varint` walk | 2307 | 8912 | 42100 | 761 |
| Google C++ `CodedInputStream` | 2164 | 10471 | 45284 | 735 |
| Google C++ `CodedInputStream` + SPEC checks | 1909 | 7357 | 29894 | 682 |
| same source, rustc (bounds-checked) | 1377 | 4704 | 21785 | 617 |

Largest run-to-run spread: 7.6%.

Full schema-aware parses into generated messages (more work; not directly comparable to a walk):

| decoder | small | medium | large | varint-heavy |
|---|---:|---:|---:|---:|
| C++ full parse (reused msg) | 1130 | 1239 | 1404 | 1021 |
| C++ full parse (arena/msg) | 587 | 767 | 958 | 704 |
| upb full parse (arena/msg) | 786 | 928 | 994 | 487 |
| prost full decode (new msg) | 654 | 550 | 571 | 408 |
| prost full merge (reused msg) | 1122 | 717 | 665 | 555 |

Takeaways:
- The proved Rattle decoder is the fastest walker on small and varint-heavy data, and within 3-6%
  of upb on medium/large (inside run-to-run spread).
- 1.2-1.5x Google's `CodedInputStream`; 1.4-1.9x when Google does the same SPEC checks.
- Versus the identical source compiled by rustc: 2.4x (small), 2.7x (medium), 2.5x (large),
  1.6x (varint). The bounds/overflow checks are proved away instead of checked at run time.
- On varint-heavy data, Google's schema-aware C++ parse (1021 MB/s) is still slightly faster than any
  schema-less walker: generated code knows each field's type and skips the generic tag dispatch.

## Optimizations tried (each re-proved, then timed A/B against the baseline, 9 runs)

| try | change | small | medium | large | varint | kept? |
|---|---|---:|---:|---:|---:|---|
| e1 | 1-byte fast path at the top of `read_varint` | +1% | +1% | +9% | -3 to -5% | no |
| **e2** | e1 + a `'fast` loop used when >= 10 bytes are left, no per-byte length check | **+5%** | ~0 | **+5%** | **+3%** | **yes** |
| e3 | e2's fast loop without the 1-byte path | -5% | -9% | -5% | -8% | no |

e2 needed one new loop invariant (`fast` in `proofs/Invariants.antt`); the default tactic closed
every goal, including the functional ones. O3 already inlines `read_varint` into `walk` and unrolls
its loop, so the remaining gap to upb on medium/large is per-field dispatch. Next ideas: a
single-byte-tag fast path inside `walk`; reading 8 bytes at once for varints (needs a lemma relating
a u64 load to the byte list).
