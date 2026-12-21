/* upb_walk.h - schema-less top-level walk using upb's public wire reader
 * (upb_EpsCopyInputStream + upb_WireReader_*). upb/Google semantics, which
 * differ from SPEC.md in a few corner cases (see README "Divergences"). */
#ifndef PBWIRE_UPB_WALK_H
#define PBWIRE_UPB_WALK_H
#include <stdint.h>
#include "upb/wire/eps_copy_input_stream.h"
#include "upb/wire/reader.h"

typedef struct {
  uint64_t fields, xor_, bytes;
} walk_result;

static inline int upb_walk(const uint8_t *p, size_t n, walk_result *r) {
  const char *ptr = (const char *)p;
  upb_EpsCopyInputStream s;
  upb_EpsCopyInputStream_Init(&s, &ptr, n, false);
  uint64_t fields = 0, x = 0, bytes = 0;
  while (!upb_EpsCopyInputStream_IsDone(&s, &ptr)) {
    uint32_t tag;
    ptr = upb_WireReader_ReadTag(ptr, &tag);
    if (!ptr) return 0;
    if (upb_WireReader_GetFieldNumber(tag) == 0) return 0;
    switch (upb_WireReader_GetWireType(tag)) {
      case kUpb_WireType_Varint: {
        uint64_t v;
        ptr = upb_WireReader_ReadVarint(ptr, &v);
        if (!ptr) return 0;
        x ^= v;
        break;
      }
      case kUpb_WireType_64Bit: {
        uint64_t v;
        ptr = upb_WireReader_ReadFixed64(ptr, &v);
        x ^= v;
        break;
      }
      case kUpb_WireType_32Bit: {
        uint32_t v;
        ptr = upb_WireReader_ReadFixed32(ptr, &v);
        x ^= v;
        break;
      }
      case kUpb_WireType_Delimited: {
        int size;
        ptr = upb_WireReader_ReadSize(ptr, &size);
        if (!ptr) return 0;
        ptr = upb_EpsCopyInputStream_Skip(&s, ptr, size);
        if (!ptr) return 0;
        bytes += (uint64_t)size;
        break;
      }
      default:
        return 0;
    }
    fields++;
  }
  /* IsDone() returns true both at the clean end and on overrun (e.g. a
   * truncated fixed64 or varint read into the slop region). */
  if (upb_EpsCopyInputStream_IsError(&s)) return 0;
  r->fields = fields;
  r->xor_ = x;
  r->bytes = bytes;
  return 1;
}

#endif
