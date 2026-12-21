/* fast_walk.c - example "extra decoder": a hand-optimized C implementation of
 * SPEC.md, written as a stand-in for the future Rattle decoder.
 *
 * It exists to (1) exercise run_bench.sh's extra-decoder path, including the
 * external timing used when a binary prints no time_ns, and (2) give a
 * "what does a careful hand-written C walker achieve" baseline.
 *
 *   cc -O2 -march=native -o fast_walk examples/fast_walk.c
 *   ./run_bench.sh fast_walk=./fast_walk
 *
 * Deliberately self-contained (no shared headers) and prints no timing.
 * Technique: when >= 21 bytes remain (max tag 10 + max varint 10 + 1), varints
 * are decoded without per-byte bounds checks; near the end of the message it
 * falls back to the fully checked path.
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint64_t fields, x, bytes; } res;

/* Unchecked varint: caller guarantees >= 10 readable bytes at p.
 * Returns bytes consumed, or 0 if invalid (11+ bytes, or 10th byte > 1). */
static inline int vu(const uint8_t *p, uint64_t *out) {
  uint64_t b = p[0];
  if (__builtin_expect(b < 0x80, 1)) { *out = b; return 1; }
  uint64_t v = b & 0x7f;
  b = p[1]; v |= (b & 0x7f) << 7;  if (b < 0x80) { *out = v; return 2; }
  b = p[2]; v |= (b & 0x7f) << 14; if (b < 0x80) { *out = v; return 3; }
  b = p[3]; v |= (b & 0x7f) << 21; if (b < 0x80) { *out = v; return 4; }
  b = p[4]; v |= (b & 0x7f) << 28; if (b < 0x80) { *out = v; return 5; }
  b = p[5]; v |= (b & 0x7f) << 35; if (b < 0x80) { *out = v; return 6; }
  b = p[6]; v |= (b & 0x7f) << 42; if (b < 0x80) { *out = v; return 7; }
  b = p[7]; v |= (b & 0x7f) << 49; if (b < 0x80) { *out = v; return 8; }
  b = p[8]; v |= (b & 0x7f) << 56; if (b < 0x80) { *out = v; return 9; }
  b = p[9]; if (b > 1) return 0;
  *out = v | (b << 63);
  return 10;
}

/* Checked varint: at most `rem` bytes available. 0 = invalid/truncated. */
static int vc(const uint8_t *p, size_t rem, uint64_t *out) {
  uint64_t v = 0;
  for (int k = 0; k < 10; k++) {
    if ((size_t)k >= rem) return 0;
    uint64_t b = p[k];
    if (k == 9) {
      if (b > 1) return 0;
      *out = v | (b << 63);
      return 10;
    }
    v |= (b & 0x7f) << (7 * k);
    if (b < 0x80) { *out = v; return k + 1; }
  }
  return 0;
}

static int walk(const uint8_t *p, size_t n, res *r) {
  const uint8_t *end = p + n;
  uint64_t fields = 0, x = 0, bytes = 0;
  while (p < end) {
    size_t rem = (size_t)(end - p);
    uint64_t tag, v;
    int k;
    int fast = rem >= 21;
    k = fast ? vu(p, &tag) : vc(p, rem, &tag);
    if (!k || tag > 0xFFFFFFFFull || (tag >> 3) == 0) return 0;
    p += k;
    rem -= (size_t)k;
    switch (tag & 7) {
      case 0:
        k = fast ? vu(p, &v) : vc(p, rem, &v);
        if (!k) return 0;
        p += k;
        x ^= v;
        break;
      case 1:
        if (rem < 8) return 0;
        memcpy(&v, p, 8); /* little-endian host assumed (x86-64, arm64) */
        p += 8;
        x ^= v;
        break;
      case 5: {
        if (rem < 4) return 0;
        uint32_t w;
        memcpy(&w, p, 4);
        p += 4;
        x ^= w;
        break;
      }
      case 2:
        k = fast ? vu(p, &v) : vc(p, rem, &v);
        if (!k) return 0;
        p += k;
        rem -= (size_t)k;
        if (v > rem) return 0;
        p += v;
        bytes += v;
        break;
      default:
        return 0;
    }
    fields++;
  }
  r->fields = fields;
  r->x = x;
  r->bytes = bytes;
  return 1;
}

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "usage: %s ITER < corpus\n", argv[0]); return 64; }
  long iters = strtol(argv[1], 0, 10);
  size_t cap = 1 << 20, len = 0, got;
  uint8_t *buf = malloc(cap);
  while ((got = fread(buf + len, 1, cap - len, stdin)) > 0)
    if ((len += got) == cap) buf = realloc(buf, cap *= 2);
  size_t count = 0, mcap = 1024, pos = 0;
  size_t *off = malloc(mcap * sizeof *off), *sz = malloc(mcap * sizeof *sz);
  while (pos < len) {
    if (len - pos < 4) return 2;
    uint32_t m = buf[pos] | buf[pos + 1] << 8 | buf[pos + 2] << 16 | (uint32_t)buf[pos + 3] << 24;
    pos += 4;
    if (m > len - pos) return 2;
    if (count == mcap) {
      mcap *= 2;
      off = realloc(off, mcap * sizeof *off);
      sz = realloc(sz, mcap * sizeof *sz);
    }
    off[count] = pos;
    sz[count++] = m;
    pos += m;
  }
  if (iters == 0) {
    for (size_t i = 0; i < count; i++) {
      res r;
      if (walk(buf + off[i], sz[i], &r))
        printf("fields=%" PRIu64 " xor=%016" PRIx64 " bytes=%" PRIu64 "\n", r.fields, r.x, r.bytes);
      else
        puts("error");
    }
    return 0;
  }
  uint64_t ok = 0, err = 0, f = 0, x = 0, b = 0;
  for (long it = 0; it < iters; it++) {
    ok = err = f = x = b = 0;
    for (size_t i = 0; i < count; i++) {
      res r;
      if (walk(buf + off[i], sz[i], &r)) { ok++; f += r.fields; x ^= r.x; b += r.bytes; }
      else err++;
    }
    __asm__ volatile("" ::: "memory");
  }
  printf("msgs=%zu ok=%" PRIu64 " err=%" PRIu64 " fields=%" PRIu64 " xor=%016" PRIx64
         " bytes=%" PRIu64 "\n", count, ok, err, f, x, b);
  return 0;
}
