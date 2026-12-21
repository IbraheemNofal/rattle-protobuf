#!/usr/bin/env python3
"""Deterministic corpus generator for pbwire-bench.

Writes corpora of u32-LE-length-prefixed protobuf messages conforming to
proto/bench.proto. The encoder is hand-written (no protobuf dependency) and
emits canonical proto3 encoding in field-number order, so the C++ library
re-serializes every message byte-for-byte identically (checked by
`bench_cpp --roundtrip`).

usage: gen_corpus.py OUTDIR [--scale S] [--seed N]
  scale 1.0 -> ~8 MiB per benchmark corpus.  Also writes malformed.bin and
  edge.bin (+ .txt label files) which are small and scale-independent.
"""
import argparse
import os
import random
import struct

# ---------------------------------------------------------------- encoding

def varint(v):
    v &= (1 << 64) - 1
    out = bytearray()
    while True:
        b = v & 0x7F
        v >>= 7
        if v:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def zigzag(v):
    return ((v << 1) ^ (v >> 63)) & ((1 << 64) - 1)


def tag(field, wt):
    return varint((field << 3) | wt)


def f_varint(field, v):
    return tag(field, 0) + varint(v) if v else b""


def f_sint(field, v):
    return f_varint(field, zigzag(v))


def f_fixed32(field, raw):
    return tag(field, 5) + struct.pack("<I", raw) if raw else b""


def f_fixed64(field, raw):
    return tag(field, 1) + struct.pack("<Q", raw) if raw else b""


def f_double(field, d):
    return tag(field, 1) + struct.pack("<d", d) if d != 0.0 else b""


def f_float(field, f):
    return tag(field, 5) + struct.pack("<f", f) if f != 0.0 else b""


def f_len(field, payload, force=False):
    if not payload and not force:
        return b""
    return tag(field, 2) + varint(len(payload)) + payload


def packed_varints(field, vals):
    return f_len(field, b"".join(varint(v) for v in vals))


def packed_fixed64(field, vals):
    return f_len(field, b"".join(struct.pack("<Q", v) for v in vals))


# ---------------------------------------------------------------- generators

ALNUM = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-"


def rstr(r, lo, hi):
    return "".join(r.choice(ALNUM) for _ in range(r.randint(lo, hi))).encode()


def rbytes(r, lo, hi):
    return r.randbytes(r.randint(lo, hi))


def mixed_u64(r):
    """A varint value whose encoded length is spread over 1..10 bytes."""
    bits = r.choice([3, 6, 7, 10, 14, 20, 21, 28, 35, 42, 49, 56, 63, 64])
    return r.getrandbits(bits)


def inner(r, ndeltas):
    m = f_varint(1, r.randint(1, 100000))
    m += f_len(2, rstr(r, 4, 24))
    m += f_double(3, r.uniform(-1e6, 1e6))
    m += packed_varints(4, [zigzag(r.randint(-5000, 5000)) for _ in range(ndeltas)])
    return m


def record(r, *, name=(8, 16), payload=(0, 0), ninner_deltas=0, children=(0, 0),
           child_deltas=(0, 0), counts=(0, 0), samples=(0, 0), tags=(0, 0),
           full=True):
    m = f_varint(1, r.getrandbits(40) | 1)
    m += f_varint(2, 1_700_000_000_000 + r.getrandbits(32))
    status = r.choice([0, 1, 2, 3, 4, -1, -2]) if full else r.randint(0, 5)
    m += f_varint(3, status)  # negative int32 -> sign-extended 10-byte varint
    m += f_sint(4, r.randint(-1000, 1000))
    if full:
        m += f_sint(5, r.randint(-(1 << 40), 1 << 40))
        m += f_fixed32(6, r.getrandbits(32))
        m += f_fixed64(7, r.getrandbits(64))
    m += f_double(8, r.uniform(-1e9, 1e9))
    if full:
        m += f_float(9, r.uniform(0.0, 1.0))
    m += f_varint(10, r.randint(0, 1))
    m += f_len(11, rstr(r, *name))
    if payload[1]:
        m += f_len(12, rbytes(r, *payload))
    if full:
        m += f_len(13, inner(r, ninner_deltas), force=True)
    for _ in range(r.randint(*children)):
        m += f_len(14, inner(r, r.randint(*child_deltas)), force=True)
    if counts[1]:
        m += packed_varints(15, [r.getrandbits(r.choice([4, 7, 12, 20, 32])) for _ in
                                 range(r.randint(*counts))])
    if samples[1]:
        m += packed_fixed64(16, [r.getrandbits(64) for _ in range(r.randint(*samples))])
    for _ in range(r.randint(*tags)):
        m += f_len(17, rstr(r, 3, 15), force=True)
    if full:
        m += f_fixed32(18, r.getrandbits(32))
        m += f_varint(2000, r.getrandbits(30))
    return m


def gen_small(r):
    return record(r, name=(12, 24), full=False)


def gen_medium(r):
    return record(r, name=(20, 40), payload=(100, 300), ninner_deltas=10,
                  children=(3, 6), child_deltas=(2, 10), counts=(30, 50),
                  samples=(8, 12), tags=(3, 8))


def gen_large(r):
    return record(r, name=(40, 80), payload=(8000, 12000), ninner_deltas=200,
                  children=(330, 450), child_deltas=(5, 30), counts=(3200, 4400),
                  samples=(1500, 2300), tags=(200, 300))


def gen_varint(r):
    m = b""
    for field in (1, 2, 3, 4, 5):
        for _ in range(r.randint(25, 45)):
            if field == 1:
                m += tag(1, 0) + varint(mixed_u64(r))
            elif field == 2:
                v = r.getrandbits(r.choice([7, 14, 31, 62]))
                m += tag(2, 0) + varint(-v if r.random() < 0.3 else v)
            elif field == 3:
                m += tag(3, 0) + varint(zigzag(r.randint(-(1 << 40), 1 << 40) >> r.randint(0, 40)))
            elif field == 4:
                m += tag(4, 0) + varint(r.getrandbits(r.choice([7, 14, 21, 32])))
            else:
                m += tag(5, 0) + varint(r.randint(0, 1))
    return m


# ---------------------------------------------------------------- malformed / edge

def malformed_cases(r):
    """(label, bytes) pairs that the reference walker must reject."""
    base = gen_small(r)
    cases = [
        ("truncated varint value", tag(1, 0) + b"\x80\x80"),
        ("truncated varint value at end of valid msg", base + tag(1, 0) + b"\xff"),
        ("truncated tag", b"\x80"),
        ("truncated tag after valid msg", base + b"\xf0"),
        ("overlong varint value (11 bytes)", tag(1, 0) + b"\x80" * 10 + b"\x00"),
        ("10th byte = 0x02", tag(1, 0) + b"\xff" * 9 + b"\x02"),
        ("10th byte = 0x7f", tag(1, 0) + b"\xff" * 9 + b"\x7f"),
        ("10th byte has continuation bit", tag(1, 0) + b"\xff" * 9 + b"\x81\x00"),
        ("overlong tag (11 bytes)", b"\x88" + b"\x80" * 9 + b"\x00" + b"\x01"),
        ("tag value > 2^32-1", varint((1 << 32) | 8) + b"\x01"),
        ("tag 10th byte = 0x02", b"\x88" + b"\x80" * 8 + b"\x02" + b"\x01"),
        ("wire type 3 (start group)", tag(1, 3) + tag(1, 4)),
        ("wire type 4 (end group)", tag(1, 4)),
        ("wire type 6", tag(1, 6) + b"\x00"),
        ("wire type 7", tag(1, 7) + b"\x00"),
        ("group after valid fields", base + tag(9, 3) + tag(9, 4)),
        ("field number 0, varint", b"\x00\x01"),
        ("field number 0, LEN", b"\x02\x00"),
        ("field 0 via non-canonical tag", b"\x80\x00\x01"),
        ("length past end", tag(11, 2) + varint(10) + b"abc"),
        ("length past end by 1", tag(11, 2) + varint(4) + b"abc"),
        ("length 2^32 (would wrap u32)", tag(11, 2) + varint(1 << 32) + b"x"),
        ("length 2^63", tag(11, 2) + varint(1 << 63) + b"x"),
        ("length 2^64-1", tag(11, 2) + varint((1 << 64) - 1) + b"x"),
        ("length 2^31 (negative as int32)", tag(11, 2) + varint(1 << 31) + b"x"),
        ("truncated length varint", tag(11, 2) + b"\x80"),
        ("fixed32 truncated", tag(6, 5) + b"\x01\x02\x03"),
        ("fixed64 truncated", tag(7, 1) + b"\x01\x02\x03\x04\x05\x06\x07"),
        ("fixed64 truncated after valid msg", base + tag(7, 1) + b"\x00"),
    ]
    # random truncations of valid medium messages (most, not all, are invalid)
    for i in range(20):
        m = gen_medium(r)
        cut = r.randint(1, len(m) - 1)
        cases.append((f"medium msg truncated at {cut}/{len(m)}", m[:cut]))
    return cases


def edge_cases(r):
    """(label, bytes) pairs that are valid per the spec (all must be accepted)."""
    return [
        ("empty message", b""),
        ("single varint 0", tag(1, 0) + b"\x00"),
        ("max uint64 varint (10th byte 0x01)", tag(1, 0) + b"\xff" * 9 + b"\x01"),
        ("non-canonical 10-byte zero", tag(1, 0) + b"\x80" * 9 + b"\x00"),
        ("non-canonical 2-byte value 1", tag(1, 0) + b"\x81\x00"),
        ("non-canonical 5-byte tag", b"\x88\x80\x80\x80\x00" + b"\x05"),
        ("non-canonical 10-byte tag", b"\x88" + b"\x80" * 8 + b"\x00" + b"\x05"),
        ("max field number 2^29-1", tag((1 << 29) - 1, 0) + b"\x07"),
        ("max tag value 0xFFFFFFFD (field 2^29-1, wt 5)", varint(((1 << 29) - 1) << 3 | 5) + b"\x01\x02\x03\x04"),
        ("zero-length LEN", tag(11, 2) + b"\x00"),
        ("LEN exactly to end", tag(12, 2) + varint(5) + b"hello"),
        ("LEN with non-canonical length", tag(12, 2) + b"\x85\x00" + b"hello"),
        ("unknown field numbers", tag(99, 0) + b"\x01" + tag(12345, 2) + b"\x01x"),
        ("repeated scalar field", tag(1, 0) + b"\x01" + tag(1, 0) + b"\x02"),
        ("wrong wire type for schema", tag(1, 2) + b"\x01x" + tag(11, 0) + b"\x05"),
        ("fixed32 + fixed64", tag(6, 5) + b"\xff\xff\xff\xff" + tag(7, 1) + b"\xff" * 8),
        ("garbage inside LEN payload (not inspected)", tag(13, 2) + varint(4) + b"\xff\xff\xff\xff"),
        ("negative int32 (10 bytes)", tag(3, 0) + varint(-1)),
        ("valid small", gen_small(r)),
        ("valid medium", gen_medium(r)),
        ("valid varint-heavy", gen_varint(r)),
    ]


# ---------------------------------------------------------------- output

def write_corpus(path, msgs):
    with open(path, "wb") as f:
        for m in msgs:
            f.write(struct.pack("<I", len(m)))
            f.write(m)


def write_labeled(outdir, name, cases):
    write_corpus(os.path.join(outdir, name + ".bin"), [m for _, m in cases])
    with open(os.path.join(outdir, name + ".txt"), "w") as f:
        for i, (label, m) in enumerate(cases):
            f.write(f"{i}\t{len(m)}\t{label}\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("outdir")
    ap.add_argument("--scale", type=float, default=1.0)
    ap.add_argument("--seed", type=int, default=20261219)
    a = ap.parse_args()
    os.makedirs(a.outdir, exist_ok=True)
    target = int(8 * 1024 * 1024 * a.scale)
    for name, fn in (("small", gen_small), ("medium", gen_medium),
                     ("large", gen_large), ("varint", gen_varint)):
        r = random.Random(f"{a.seed}-{name}")
        msgs, total = [], 0
        while total < target or len(msgs) < 4:
            m = fn(r)
            msgs.append(m)
            total += len(m)
        write_corpus(os.path.join(a.outdir, name + ".bin"), msgs)
        print(f"{name:8s} {len(msgs):8d} msgs  {total:10d} B  avg {total / len(msgs):9.1f} B/msg")
    r = random.Random(f"{a.seed}-bad")
    write_labeled(a.outdir, "malformed", malformed_cases(r))
    write_labeled(a.outdir, "edge", edge_cases(r))
    print("malformed / edge written")


if __name__ == "__main__":
    main()
