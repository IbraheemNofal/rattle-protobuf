// libfuzzer_diff.cc - coverage-guided variant of the differential test.
// Built with clang -fsanitize=fuzzer,address,undefined (see build.sh).
// Aborts if the reference walker and the strict CodedInputStream walker
// disagree on accept/reject or on any output value; ASan/UBSan police the
// reference walker's memory accesses (input is an exact-size buffer).
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
#include "pbwire_walk.h"
}
#include "cis_walk.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  pbwire_result a, b;
  int e = pbwire_walk(data, size, &a);
  bool s = cis_walk(data, size, &b, true);
  bool ok = (e == PBWIRE_OK);
  if (ok != s || (ok && (a.fields != b.fields || a.xor_ != b.xor_ || a.bytes != b.bytes))) {
    fprintf(stderr, "MISMATCH ref=%d(err %d) strict=%d\n", ok, e, s);
    abort();
  }
  return 0;
}
