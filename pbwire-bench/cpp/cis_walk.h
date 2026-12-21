// cis_walk.h - schema-less top-level walk built on Google's
// google::protobuf::io::CodedInputStream.
//
// strict == false: "Google semantics" - the loop a C++ programmer would write
//   with the CodedInputStream API (ReadTag, ReadVarint64, ReadLittleEndian32/64,
//   ReadVarintSizeAsInt, Skip), plus the usual field-number-0 rejection.
// strict == true: tag/varints/lengths are read with ReadVarint64 and the extra
//   SPEC.md rules (10th byte <= 1, tag <= 0xFFFFFFFF, any length > remaining)
//   are checked on top, so the result must equal pbwire_ref exactly.
#ifndef PBWIRE_CIS_WALK_H
#define PBWIRE_CIS_WALK_H

#include <google/protobuf/io/coded_stream.h>

#include <cstdint>

#ifndef PBWIRE_WALK_H
typedef struct {
  uint64_t fields, xor_, bytes;
} pbwire_result;
#endif

namespace cis_detail {
// After a successful ReadVarint64 that started at `start`, reject a 10-byte
// encoding whose last byte carries bits beyond bit 63 (SPEC.md rule V2).
inline bool TenthByteOk(const uint8_t* p, int start, int end) {
  return end - start < 10 || p[start + 9] <= 1;
}
}  // namespace cis_detail

inline bool cis_walk(const uint8_t* p, size_t n, pbwire_result* r, bool strict) {
  using google::protobuf::io::CodedInputStream;
  CodedInputStream in(p, (int)n);
  uint64_t fields = 0, x = 0, bytes = 0;
  while (in.CurrentPosition() < (int)n) {
    uint32_t tag;
    if (strict) {
      int s = in.CurrentPosition();
      uint64_t t64;
      if (!in.ReadVarint64(&t64)) return false;
      if (!cis_detail::TenthByteOk(p, s, in.CurrentPosition())) return false;
      if (t64 > 0xFFFFFFFFull) return false;
      tag = (uint32_t)t64;
    } else {
      tag = in.ReadTag();
    }
    if ((tag >> 3) == 0) return false;  // includes ReadTag()'s 0 = error
    switch (tag & 7) {
      case 0: {
        int s = in.CurrentPosition();
        uint64_t v;
        if (!in.ReadVarint64(&v)) return false;
        if (strict && !cis_detail::TenthByteOk(p, s, in.CurrentPosition())) return false;
        x ^= v;
        break;
      }
      case 1: {
        uint64_t v;
        if (!in.ReadLittleEndian64(&v)) return false;
        x ^= v;
        break;
      }
      case 5: {
        uint32_t v;
        if (!in.ReadLittleEndian32(&v)) return false;
        x ^= v;
        break;
      }
      case 2: {
        uint64_t len;
        if (strict) {
          int s = in.CurrentPosition();
          if (!in.ReadVarint64(&len)) return false;
          if (!cis_detail::TenthByteOk(p, s, in.CurrentPosition())) return false;
          if (len > (uint64_t)((int)n - in.CurrentPosition())) return false;
        } else {
          int ilen;
          if (!in.ReadVarintSizeAsInt(&ilen)) return false;
          len = (uint64_t)ilen;
        }
        if (!in.Skip((int)len)) return false;
        bytes += len;
        break;
      }
      default:
        return false;
    }
    fields++;
  }
  r->fields = fields;
  r->xor_ = x;
  r->bytes = bytes;
  return true;
}

#endif
