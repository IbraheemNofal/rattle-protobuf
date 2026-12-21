# pbwire walker specification (v1)

This is the exact contract that `ref/pbwire_walk.h` (the reference) implements
and that any other decoder in this benchmark, including a Rattle-written one,
must reproduce bit-for-bit. Where this spec and the reference disagree, the
reference is wrong; report it.

The walker is a **schema-less, top-level** protobuf wire-format walker: it
decodes every top-level field's tag and value, but does not look inside
length-delimited payloads (sub-messages, strings, packed arrays).

## 1. Corpus file format

A corpus is a sequence of frames, with nothing before, between or after them:

    frame := len:u32 (little-endian)  body:len bytes

- `len` may be 0 (an empty message).
- A file that ends inside a length prefix or inside a body is a broken corpus,
  not a malformed message. Decoders should print a message to stderr and exit
  with status 2. (The benchmark never feeds such files.)
- Each body is one message M of `n = len` bytes. Messages are independent.

## 2. Notation

`M[i]` is byte i of the message (0-based). `pos` is the current offset, starting
at 0. "Remaining" means `n - pos`. All arithmetic is on unbounded integers
unless stated: no wrap-around is allowed to turn a reject into an accept.

## 3. Walking one message

### 3.1 Varint decoding (used for tags, varint values and lengths)

A varint is read starting at `pos`:

    v = 0
    for k = 0, 1, ..., 9:
        if pos >= n:                    REJECT  (truncated varint)
        b = M[pos]; pos += 1
        if k == 9:                      # the 10th byte
            if b > 0x01:                REJECT  (overlong / overflowing varint)
            v |= b << 63
            return v
        v |= (b & 0x7F) << (7*k)
        if b < 0x80: return v

Consequences, all intentional:

- V1. At most 10 bytes. An 11th byte is never read: a 10th byte with the
  continuation bit set (>= 0x80) is rejected by the `b > 0x01` rule.
- V2. The 10th byte may only be 0x00 or 0x01 (it carries only bit 63). Values
  0x02..0x7F would carry bits beyond 64 and are rejected (Google's C++ and upb
  readers silently drop those bits instead; see README "Divergences").
- V3. Non-canonical (zero-padded) encodings are accepted at any length up to
  10 bytes, e.g. `81 00` = 1 and `80 80 80 80 80 80 80 80 80 00` = 0.
- The result is an unsigned 64-bit value.

### 3.2 Field loop

    fields = 0; xor = 0; bytes = 0
    while pos < n:
        tag = read_varint()                        # rules of 3.1
        if tag > 0xFFFFFFFF:            REJECT     (tag out of 32-bit range)
        field_number = tag >> 3
        wire_type    = tag & 7
        if field_number == 0:           REJECT
        switch wire_type:
          0 (VARINT): v = read_varint();            xor ^= v
          1 (I64):    if remaining < 8: REJECT
                      v = M[pos..pos+8) as u64 little-endian; pos += 8; xor ^= v
          5 (I32):    if remaining < 4: REJECT
                      v = M[pos..pos+4) as u32 little-endian, zero-extended to 64 bits
                      pos += 4;                      xor ^= v
          2 (LEN):    L = read_varint()
                      if L > remaining:  REJECT     (length past end; compare as u64,
                                                     before any addition)
                      pos += L;                      bytes += L
                      (payload bytes are not inspected at all)
          3, 4 (SGROUP, EGROUP):        REJECT     (groups are not supported)
          6, 7:                         REJECT     (invalid wire types)
        fields += 1
    ACCEPT with (fields, xor, bytes)

Notes:

- The tag uses the same varint rules as values, so tags may be non-canonical
  and up to 10 bytes long as long as the decoded value is <= 0xFFFFFFFF.
  (upb rejects tags longer than 5 bytes; see README "Divergences".)
- The maximum field number is therefore 2^29 - 1; there is no other
  field-number restriction (19000-19999 "reserved" numbers are accepted).
- A message is rejected as a whole: no partial results are reported.
- `fields` counts every accepted top-level field (all wire types).
- `bytes` is the sum of the declared lengths of LEN fields.
- `xor` combines VARINT values (full 64-bit, no zigzag or sign interpretation)
  and raw I32 / I64 bit patterns (no float interpretation).
- An empty message (n = 0) is accepted: `fields=0 xor=0000000000000000 bytes=0`.
- The walker never reads `M[i]` for `i >= n` (the reference is fuzzed under
  AddressSanitizer with exact-size buffers).

## 4. Output format

Per message (verify mode), exactly one line:

    fields=<decimal u64> xor=<16 lowercase hex digits> bytes=<decimal u64>
    error

e.g. `fields=6 xor=c1c8af3d0e9bffef bytes=8`. No other output on stdout.

Aggregate over a corpus (benchmark mode), one line:

    msgs=<count> ok=<accepted> err=<rejected> fields=<sum> xor=<xor of per-message xor> bytes=<sum>

Sums and xor are over accepted messages only. Sums are mod 2^64.

## 5. Decoder CLI contract (for the benchmark and for the Rattle decoder)

    decoder ITER < corpus.bin

- `ITER = 0`: verify mode. Print one line per message (section 4), in order.
- `ITER >= 1`: load the whole corpus first, then walk every message ITER times
  (the loop being measured), then print the aggregate line once (from the last
  pass; every pass gives the same result). The decoder must not skip passes,
  cache results across passes, or exploit the fact that passes repeat.
- Optional: print `time_ns=<nanoseconds spent in the ITER loop>` on **stderr**.
  If absent, `run_bench.sh` times the process from outside as
  `(wall(ITER=N) - wall(ITER=1)) / (N-1)` per pass.
- Exit status 0 on success (rejecting messages is still success).

`run_bench.sh` checks a decoder by comparing its verify-mode output with
`pbwire_ref` on `corpus/edge.bin`, `corpus/malformed.bin` and 100 000
fuzz-generated messages, and its aggregate line on every benchmark corpus.

## 6. Test vectors

`corpus/*.expected` hold the reference's verify-mode output for `edge.bin`,
`malformed.bin` and `sample_varint.bin`; `corpus/*.txt` label each case;
`corpus/EXPECTED.txt` lists the aggregate line for each checked-in corpus.
A few spot checks (hex bytes -> expected line):

| input (hex)                         | result                                      | rule |
|-------------------------------------|---------------------------------------------|------|
| (empty)                             | `fields=0 xor=0000000000000000 bytes=0`     |      |
| `08 ff ff ff ff ff ff ff ff ff 01`  | `fields=1 xor=ffffffffffffffff bytes=0`     | V2 ok |
| `08 ff ff ff ff ff ff ff ff ff 02`  | `error`                                     | V2   |
| `08 80 80 80 80 80 80 80 80 80 00`  | `error`                                     | V1 (11 bytes) |
| `88 80 80 80 80 80 80 80 80 00 05`  | `fields=1 xor=0000000000000005 bytes=0`     | 10-byte tag ok |
| `f8 b0 80 80 10 7f`                 | `error`                                     | tag > 2^32-1 |
| `00 01` / `02 00`                   | `error`                                     | field 0 |
| `0b 0c`                             | `error`                                     | group |
| `5a 0a 61 62 63`                    | `error`                                     | LEN past end |
| `35 ff ff ff ff 39 ff ff ff ff ff ff ff ff` | `fields=2 xor=ffffffff00000000 bytes=0` | I32 zero-extended |
| `6a 04 ff ff ff ff`                 | `fields=1 xor=0000000000000000 bytes=4`     | payload not inspected |
