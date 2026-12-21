/* bench_upb.c - upb (Google's C protobuf kernel; the engine behind the
 * Python, PHP and Ruby protobuf runtimes) benchmarks.
 *
 *   bench_upb ITER [MODE] [TYPE] < corpus.bin
 *
 * MODE:
 *   full   upb_Decode into a generated message, fresh arena per message
 *          (arena seeded with a reusable 256 KiB block, as a server would)
 *   wire   schema-less top-level walk with upb's public wire reader
 *          (upb_EpsCopyInputStream + upb_WireReader_*), Google/upb semantics
 * TYPE: Record (default) or VarintHeavy
 */
#include <inttypes.h>
#include <string.h>

#include "../common/harness.h"
#include "bench.upb.h"
#include "upb/mem/arena.h"
#include "upb/wire/decode.h"
#include "upb_walk.h"

static char arena_block[256 * 1024];

static int upb_full(const uint8_t *p, size_t n, int varint) {
  upb_Arena *a = upb_Arena_Init(arena_block, sizeof(arena_block), &upb_alloc_global);
  void *m = varint ? (void *)pbbench_VarintHeavy_parse((const char *)p, n, a)
                   : (void *)pbbench_Record_parse((const char *)p, n, a);
  upb_Arena_Free(a);
  return m != NULL;
}

int main(int argc, char **argv) {
  long iters = pb_parse_iters(argc, argv);
  const char *mode = argc > 2 ? argv[2] : "full";
  const char *type = argc > 3 ? argv[3] : "Record";
  int varint = strcmp(type, "VarintHeavy") == 0;
  int wire = strcmp(mode, "wire") == 0;
  if (!wire && strcmp(mode, "full") != 0) {
    fprintf(stderr, "unknown mode %s\n", mode);
    return 64;
  }
  pb_corpus c;
  pb_load_stdin(&c);

  if (iters == 0) {
    for (size_t i = 0; i < c.count; i++) {
      if (wire) {
        walk_result r;
        if (upb_walk(c.msgs[i].p, c.msgs[i].n, &r))
          printf("fields=%" PRIu64 " xor=%016" PRIx64 " bytes=%" PRIu64 "\n", r.fields, r.xor_,
                 r.bytes);
        else
          puts("error");
      } else {
        puts(upb_full(c.msgs[i].p, c.msgs[i].n, varint) ? "ok" : "error");
      }
    }
    return 0;
  }

  uint64_t ok = 0, err = 0, fields = 0, x = 0, bytes = 0;
  uint64_t t0 = pb_now_ns();
  for (long it = 0; it < iters; it++) {
    ok = err = fields = x = bytes = 0;
    for (size_t i = 0; i < c.count; i++) {
      if (wire) {
        walk_result r;
        if (upb_walk(c.msgs[i].p, c.msgs[i].n, &r)) {
          ok++;
          fields += r.fields;
          x ^= r.xor_;
          bytes += r.bytes;
        } else {
          err++;
        }
      } else {
        if (upb_full(c.msgs[i].p, c.msgs[i].n, varint)) ok++; else err++;
      }
    }
    __asm__ volatile("" ::: "memory");
  }
  uint64_t t1 = pb_now_ns();
  if (wire)
    printf("msgs=%zu ok=%" PRIu64 " err=%" PRIu64 " fields=%" PRIu64 " xor=%016" PRIx64
           " bytes=%" PRIu64 "\n",
           c.count, ok, err, fields, x, bytes);
  else
    printf("msgs=%zu ok=%" PRIu64 " err=%" PRIu64 "\n", c.count, ok, err);
  fprintf(stderr, "time_ns=%" PRIu64 "\n", t1 - t0);
  return 0;
}
