/* Out-of-line wrapper so C++ code (the differential fuzzer) can call upb_walk. */
#include "upb_walk.h"

int upb_walk_extern(const uint8_t *p, size_t n, uint64_t out[3]) {
  walk_result r;
  if (!upb_walk(p, n, &r)) return 0;
  out[0] = r.fields;
  out[1] = r.xor_;
  out[2] = r.bytes;
  return 1;
}
