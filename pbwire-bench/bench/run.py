#!/usr/bin/env python3
"""Benchmark + verification driver for pbwire-bench (called by run_bench.sh).

usage: run.py --bin DIR --prost PATH --corpus DIR [--runs N] [--target-sec S]
              [--cpu N] [--extra NAME=PATH ...] [--only-extra] [--fuzzcases FILE]

Every decoder follows the CLI contract in SPEC.md section 5:
  prog ITER [args] < corpus.bin
  ITER=0  -> one line per message (verify mode)
  ITER>0  -> aggregate line on stdout; optional "time_ns=<loop ns>" on stderr.
If a decoder prints no time_ns, its loop time is measured from outside as
  (wall(ITER=N) - wall(ITER=1)) / (N - 1) per pass,
which cancels process start-up and corpus loading.
"""
import argparse
import os
import re
import shutil
import statistics
import struct
import subprocess
import sys
import time

CORPORA = ["small", "medium", "large", "varint"]
AGG_KEYS = ("ok", "err", "fields", "xor", "bytes")


def corpus_stats(path):
    data = open(path, "rb").read()
    pos = n = payload = 0
    while pos < len(data):
        (m,) = struct.unpack_from("<I", data, pos)
        pos += 4 + m
        payload += m
        n += 1
    return n, payload


def run(cmd, corpus, cpu):
    if cpu is not None and shutil.which("taskset"):
        cmd = ["taskset", "-c", str(cpu)] + cmd
    with open(corpus, "rb") as f:
        t0 = time.perf_counter_ns()
        p = subprocess.run(cmd, stdin=f, capture_output=True)
        wall = time.perf_counter_ns() - t0
    if p.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} exited {p.returncode}: {p.stderr.decode()[-300:]}")
    m = re.search(rb"time_ns=(\d+)", p.stderr)
    return p.stdout.decode(), (int(m.group(1)) if m else None), wall


def parse_agg(line):
    return dict(kv.split("=", 1) for kv in line.split() if "=" in kv)


class Decoder:
    def __init__(self, name, kind, argv_fn, walker):
        self.name, self.kind, self.argv_fn, self.walker = name, kind, argv_fn, walker

    def argv(self, iters, corpus):
        return self.argv_fn(iters, "VarintHeavy" if corpus == "varint" else "Record")


def decoders(a):
    b, p = a.bin, a.prost
    D = []
    if not a.only_extra:
        D += [
            Decoder("pbwire_ref (C reference walker)", "walk", lambda i, t: [f"{b}/pbwire_ref", str(i)], True),
            Decoder("C++ CodedInputStream walk", "walk", lambda i, t: [f"{b}/bench_cpp", str(i), "cis"], True),
            Decoder("C++ CodedInputStream walk +SPEC checks", "walk", lambda i, t: [f"{b}/bench_cpp", str(i), "cis_strict"], True),
            Decoder("upb wire-reader walk", "walk", lambda i, t: [f"{b}/bench_upb", str(i), "wire"], True),
            Decoder("prost decode_varint walk", "walk", lambda i, t: [p, str(i), "walk"], True),
        ]
    for spec in a.extra:
        name, _, path = spec.rpartition("=")
        name = name or os.path.basename(path)
        path = os.path.abspath(path)
        D.append(Decoder(f"{name} (extra)", "walk", lambda i, t, path=path: [path, str(i)], True))
    if not a.only_extra:
        D += [
            Decoder("C++ full parse (reused msg)", "full", lambda i, t: [f"{b}/bench_cpp", str(i), "full", t], False),
            Decoder("C++ full parse (arena/msg)", "full", lambda i, t: [f"{b}/bench_cpp", str(i), "arena", t], False),
            Decoder("upb full parse (arena/msg)", "full", lambda i, t: [f"{b}/bench_upb", str(i), "full", t], False),
            Decoder("prost full decode (new msg)", "full", lambda i, t: [p, str(i), "full", t], False),
            Decoder("prost full merge (reused msg)", "full", lambda i, t: [p, str(i), "merge", t], False),
        ]
    return D


def verify(a, D):
    """Per-message verify (ITER=0) of every walker against pbwire_ref."""
    files = [os.path.join(a.corpus, f + ".bin") for f in ("edge", "malformed")]
    if a.fuzzcases and os.path.exists(a.fuzzcases):
        files.append(a.fuzzcases)
    ok_all = True
    print("\n== Verification: per-message output vs pbwire_ref (ITER=0) ==")
    refs = {f: run([f"{a.bin}/pbwire_ref", "0"], f, None)[0].splitlines() for f in files}
    for d in D:
        if not d.walker or d.name.startswith("pbwire_ref"):
            continue
        parts = []
        for f in files:
            try:
                out = run(d.argv(0, "x"), f, None)[0].splitlines()
            except Exception as e:  # noqa: BLE001
                parts.append(f"{os.path.basename(f)}: CRASH ({e})")
                if "SPEC" in d.name or "extra" in d.name or "prost" in d.name:
                    ok_all = False
                continue
            ref = refs[f]
            diff = sum(1 for x, y in zip(out, ref) if x != y) + abs(len(out) - len(ref))
            parts.append(f"{os.path.basename(f)}: {diff}/{len(ref)} differ")
            if diff and ("SPEC" in d.name or "extra" in d.name or "prost" in d.name):
                ok_all = False
        print(f"  {d.name:44s} " + "; ".join(parts))
    print("  (Google CIS and upb walks are expected to differ on a few malformed inputs:"
          " see README 'Divergences')")
    return ok_all


def bench(a, D):
    stats = {c: corpus_stats(os.path.join(a.corpus, c + ".bin")) for c in CORPORA}
    results = {}
    ref_agg = {}
    for c in CORPORA:
        path = os.path.join(a.corpus, c + ".bin")
        for d in D:
            # calibrate
            out, tns, wall = run(d.argv(2, c), path, a.cpu)
            agg = parse_agg(out.strip().splitlines()[-1]) if out.strip() else {}
            if d.name.startswith("pbwire_ref"):
                ref_agg[c] = agg
            if tns is not None:
                per = tns / 2
            else:
                _, _, w1 = run(d.argv(1, c), path, a.cpu)
                per = max((wall - w1), 1)
            iters = max(2, int(a.target_sec * 1e9 / max(per, 1)))
            samples = []
            for _ in range(a.runs):
                out, tns, wall = run(d.argv(iters, c), path, a.cpu)
                if tns is None:
                    _, _, w1 = run(d.argv(1, c), path, a.cpu)
                    tns = max(wall - w1, 1) * iters / max(iters - 1, 1)
                samples.append(tns / iters)
            agg = parse_agg(out.strip().splitlines()[-1]) if out.strip() else {}
            check = ""
            if d.walker and c in ref_agg:
                bad = [k for k in AGG_KEYS if k in agg and agg[k] != ref_agg[c].get(k)]
                missing = [k for k in ("fields", "xor", "bytes") if k not in agg]
                check = "MISMATCH:" + ",".join(bad) if bad else ("no-agg" if missing else "ok")
            elif not d.walker:
                check = "ok" if agg.get("err") == "0" else f"err={agg.get('err')}"
            ns_pass = statistics.median(samples)
            spread = (max(samples) - min(samples)) / ns_pass * 100 if ns_pass else 0
            n, payload = stats[c]
            results[(d.name, c)] = (payload / ns_pass * 1e3, ns_pass / n, spread, check)
            sys.stderr.write(f"  {c:7s} {d.name:44s} {payload / ns_pass * 1e3:9.1f} MB/s\n")
    return stats, results


def table(a, D, stats, results):
    print("\n== Throughput: median of %d runs, single thread%s ==" % (
        a.runs, f", pinned to CPU {a.cpu}" if a.cpu is not None else ""))
    print("corpora: " + ", ".join(
        f"{c} = {stats[c][0]} msgs / {stats[c][1] / 1e6:.1f} MB (avg {stats[c][1] / stats[c][0]:.0f} B)"
        for c in CORPORA))
    titles = {"walk": "Schema-less top-level walks (same work as SPEC.md; apples-to-apples)",
              "full": "Full schema-aware parse into generated messages (decodes nested "
                      "messages, validates UTF-8, allocates; much more work than a walk)"}
    for kind in ("walk", "full"):
        group = [d for d in D if d.kind == kind]
        if not group:
            continue
        print(f"\n### {titles[kind]}\n")
        print(f"| {'decoder':44s} | " + " | ".join(
            f"{c + ' MB/s':>11s} | {c + ' ns/msg':>13s}" for c in CORPORA) + " | check |")
        print("|" + "-" * 46 + "|" + "|".join(["-" * 13 + "|" + "-" * 15] * len(CORPORA)) + "|-------|")
        for d in group:
            cells, checks = [], set()
            for c in CORPORA:
                mbs, nsm, spread, check = results[(d.name, c)]
                cells.append(f"{mbs:11.1f} | {nsm:13.1f}")
                checks.add(check)
            chk = "ok" if checks == {"ok"} else ",".join(sorted(checks))
            print(f"| {d.name:44s} | " + " | ".join(cells) + f" | {chk} |")
    worst = max(results.items(), key=lambda kv: kv[1][2])
    print(f"\nlargest run-to-run spread (max-min)/median: {worst[1][2]:.1f}% "
          f"({worst[0][0]}, {worst[0][1]})")
    print("MB/s = 10^6 payload bytes (excluding 4-byte frame prefixes) per second; "
          "ns/msg = time per pass / message count.")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--prost", required=True)
    ap.add_argument("--corpus", required=True)
    ap.add_argument("--runs", type=int, default=5)
    ap.add_argument("--target-sec", type=float, default=0.4)
    ap.add_argument("--cpu", type=int, default=None)
    ap.add_argument("--extra", action="append", default=[])
    ap.add_argument("--only-extra", action="store_true")
    ap.add_argument("--fuzzcases")
    ap.add_argument("--no-verify", action="store_true")
    a = ap.parse_args()
    sys.stdout.reconfigure(line_buffering=True)
    if a.only_extra:
        # keep the reference so the extra decoder can be checked against it
        a.only_extra = False
        D = [d for d in decoders(a) if d.name.startswith("pbwire_ref") or "(extra)" in d.name]
    else:
        D = decoders(a)
    ok = True
    if not a.no_verify:
        ok = verify(a, D)
    stats, results = bench(a, D)
    table(a, D, stats, results)
    if not ok:
        print("\nVERIFICATION FAILED for at least one decoder that must match the spec.")
        sys.exit(1)


if __name__ == "__main__":
    main()
