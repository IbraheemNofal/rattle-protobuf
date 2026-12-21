/* pbwire_walk.h - reference protobuf top-level wire walker (see SPEC.md).
 *
 * Header-only, C99. The single function pbwire_walk() implements the exact
 * semantics in SPEC.md section 3. It is deliberately simple and branchy:
 * it is the oracle, not the fast path.
 */
#ifndef PBWIRE_WALK_H
#define PBWIRE_WALK_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
  uint64_t fields; /* number of top-level fields */
  uint64_t xor_;   /* xor of varint values and raw fixed32/fixed64 values */
  uint64_t bytes;  /* sum of length-delimited payload lengths */
} pbwire_result;

/* Error codes (only "accept vs reject" is part of the contract; the code is
 * informational and used by the fuzzer to classify divergences). */
enum {
  PBWIRE_OK = 0,
  PBWIRE_ERR_VARINT_TRUNC = 1,   /* input ended inside a varint            */
  PBWIRE_ERR_VARINT_LONG = 2,    /* >10 bytes, or 10th byte > 0x01          */
  PBWIRE_ERR_TAG_RANGE = 3,      /* tag value > 0xFFFFFFFF                  */
  PBWIRE_ERR_FIELD_ZERO = 4,     /* field number 0                          */
  PBWIRE_ERR_WIRETYPE = 5,       /* wire type 3, 4, 6 or 7                  */
  PBWIRE_ERR_FIXED_TRUNC = 6,    /* fewer than 4/8 bytes left for fixed     */
  PBWIRE_ERR_LEN_PAST_END = 7    /* length-delimited length > remaining     */
};

/* Decode one varint starting at p[*pos], bounded by n.
 * Returns 0 on success, else an error code. */
static inline int pbwire_read_varint(const uint8_t *p, size_t n, size_t *pos,
                                     uint64_t *out) {
  uint64_t v = 0;
  size_t i = *pos;
  for (int k = 0; k < 10; k++) {
    if (i >= n) return PBWIRE_ERR_VARINT_TRUNC;
    uint8_t b = p[i++];
    if (k == 9) {
      /* 10th byte: only bit 0 is meaningful (bit 63); continuation forbidden */
      if (b > 0x01) return PBWIRE_ERR_VARINT_LONG;
      v |= (uint64_t)b << 63;
      *pos = i;
      *out = v;
      return PBWIRE_OK;
    }
    v |= (uint64_t)(b & 0x7f) << (7 * k);
    if (!(b & 0x80)) {
      *pos = i;
      *out = v;
      return PBWIRE_OK;
    }
  }
  return PBWIRE_ERR_VARINT_LONG; /* unreachable */
}

/* Walk one message of n bytes. On success fills *r and returns PBWIRE_OK.
 * On failure returns an error code; *r is then unspecified. */
static inline int pbwire_walk(const uint8_t *p, size_t n, pbwire_result *r) {
  size_t pos = 0;
  uint64_t fields = 0, x = 0, bytes = 0;
  while (pos < n) {
    uint64_t tag;
    int e = pbwire_read_varint(p, n, &pos, &tag);
    if (e) return e;
    if (tag > 0xFFFFFFFFull) return PBWIRE_ERR_TAG_RANGE;
    uint32_t wt = (uint32_t)(tag & 7);
    uint64_t field = tag >> 3;
    if (field == 0) return PBWIRE_ERR_FIELD_ZERO;
    switch (wt) {
      case 0: { /* VARINT */
        uint64_t v;
        e = pbwire_read_varint(p, n, &pos, &v);
        if (e) return e;
        x ^= v;
        break;
      }
      case 1: { /* I64 */
        if (n - pos < 8) return PBWIRE_ERR_FIXED_TRUNC;
        uint64_t v = 0;
        for (int k = 0; k < 8; k++) v |= (uint64_t)p[pos + k] << (8 * k);
        pos += 8;
        x ^= v;
        break;
      }
      case 2: { /* LEN */
        uint64_t len;
        e = pbwire_read_varint(p, n, &pos, &len);
        if (e) return e;
        if (len > (uint64_t)(n - pos)) return PBWIRE_ERR_LEN_PAST_END;
        pos += (size_t)len;
        bytes += len;
        break;
      }
      case 5: { /* I32 */
        if (n - pos < 4) return PBWIRE_ERR_FIXED_TRUNC;
        uint32_t v = 0;
        for (int k = 0; k < 4; k++) v |= (uint32_t)p[pos + k] << (8 * k);
        pos += 4;
        x ^= (uint64_t)v;
        break;
      }
      default: /* 3 SGROUP, 4 EGROUP, 6, 7 */
        return PBWIRE_ERR_WIRETYPE;
    }
    fields++;
  }
  r->fields = fields;
  r->xor_ = x;
  r->bytes = bytes;
  return PBWIRE_OK;
}

#endif
