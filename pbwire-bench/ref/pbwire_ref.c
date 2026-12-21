/* pbwire_ref.c - plain C reference wire walker. Semantics: SPEC.md.
 *
 *   pbwire_ref 0 < corpus.bin   per-message lines ("fields=.. xor=.. bytes=.." or "error")
 *   pbwire_ref N < corpus.bin   walk the whole corpus N times, print aggregate line,
 *                               and "time_ns=<loop time>" on stderr
 */
#include "../common/harness.h"
#include "pbwire_walk.h"

int main(int argc, char **argv) {
  long iters = pb_parse_iters(argc, argv);
  pb_corpus c;
  pb_load_stdin(&c);

  if (iters == 0) {
    for (size_t i = 0; i < c.count; i++) {
      pbwire_result r;
      if (pbwire_walk(c.msgs[i].p, c.msgs[i].n, &r) == PBWIRE_OK)
        printf("fields=%llu xor=%016llx bytes=%llu\n", (unsigned long long)r.fields,
               (unsigned long long)r.xor_, (unsigned long long)r.bytes);
      else
        printf("error\n");
    }
    return 0;
  }

  uint64_t ok = 0, err = 0, fields = 0, x = 0, bytes = 0;
  uint64_t t0 = pb_now_ns();
  for (long it = 0; it < iters; it++) {
    ok = err = fields = x = bytes = 0;
    for (size_t i = 0; i < c.count; i++) {
      pbwire_result r;
      if (pbwire_walk(c.msgs[i].p, c.msgs[i].n, &r) == PBWIRE_OK) {
        ok++;
        fields += r.fields;
        x ^= r.xor_;
        bytes += r.bytes;
      } else {
        err++;
      }
    }
    __asm__ volatile("" ::: "memory"); /* keep passes from being merged */
  }
  uint64_t t1 = pb_now_ns();
  printf("msgs=%zu ok=%llu err=%llu fields=%llu xor=%016llx bytes=%llu\n", c.count,
         (unsigned long long)ok, (unsigned long long)err, (unsigned long long)fields,
         (unsigned long long)x, (unsigned long long)bytes);
  fprintf(stderr, "time_ns=%llu\n", (unsigned long long)(t1 - t0));
  return 0;
}
