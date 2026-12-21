// bench_cpp.cc - Google protobuf C++ benchmarks.
//
//   bench_cpp ITER [MODE] [TYPE] < corpus.bin
//
// MODE:
//   full        ParseFromArray into one reused generated message (Clear + parse)
//   arena       ParseFromArray into a fresh arena-allocated message per message
//   cis         schema-less top-level walk with io::CodedInputStream, Google's
//               own semantics (ReadTag / ReadVarint64 / ReadVarintSizeAsInt / Skip)
//   cis_strict  same walk plus the extra checks needed to match SPEC.md exactly
//   roundtrip   (ITER ignored) parse + re-serialize every message and require
//               byte equality; validates the corpus generator
// TYPE: Record (default) or VarintHeavy
//
// ITER = 0 prints one line per message (verify mode); otherwise prints the
// aggregate line on stdout and time_ns=<loop time> on stderr (SPEC.md sec. 5).
#include <google/protobuf/arena.h>
#include <google/protobuf/io/coded_stream.h>

#include <cinttypes>
#include <cstring>
#include <memory>
#include <string>

#include "bench.pb.h"

extern "C" {
#include "../common/harness.h"
}
#include "cis_walk.h"

using google::protobuf::Message;

static std::unique_ptr<Message> NewMsg(const std::string& type) {
  if (type == "VarintHeavy") return std::make_unique<pbbench::VarintHeavy>();
  return std::make_unique<pbbench::Record>();
}

static Message* NewOnArena(google::protobuf::Arena* a, bool varint) {
  if (varint) return google::protobuf::Arena::Create<pbbench::VarintHeavy>(a);
  return google::protobuf::Arena::Create<pbbench::Record>(a);
}

int main(int argc, char** argv) {
  long iters = pb_parse_iters(argc, argv);
  std::string mode = argc > 2 ? argv[2] : "full";
  std::string type = argc > 3 ? argv[3] : "Record";
  bool is_varint = type == "VarintHeavy";
  pb_corpus c;
  pb_load_stdin(&c);

  if (mode == "roundtrip") {
    auto m = NewMsg(type);
    size_t bad = 0;
    for (size_t i = 0; i < c.count; i++) {
      std::string out;
      if (!m->ParseFromArray(c.msgs[i].p, (int)c.msgs[i].n) || !m->SerializeToString(&out) ||
          out.size() != c.msgs[i].n || memcmp(out.data(), c.msgs[i].p, out.size()) != 0) {
        if (bad < 5) fprintf(stderr, "roundtrip mismatch at message %zu\n", i);
        bad++;
      }
    }
    printf("roundtrip msgs=%zu mismatches=%zu\n", c.count, bad);
    return bad ? 1 : 0;
  }

  if (mode == "cis" || mode == "cis_strict") {
    bool strict = mode == "cis_strict";
    if (iters == 0) {
      for (size_t i = 0; i < c.count; i++) {
        pbwire_result r;
        if (cis_walk(c.msgs[i].p, c.msgs[i].n, &r, strict))
          printf("fields=%" PRIu64 " xor=%016" PRIx64 " bytes=%" PRIu64 "\n", r.fields, r.xor_,
                 r.bytes);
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
        if (cis_walk(c.msgs[i].p, c.msgs[i].n, &r, strict)) {
          ok++;
          fields += r.fields;
          x ^= r.xor_;
          bytes += r.bytes;
        } else {
          err++;
        }
      }
      __asm__ volatile("" ::: "memory");
    }
    uint64_t t1 = pb_now_ns();
    printf("msgs=%zu ok=%" PRIu64 " err=%" PRIu64 " fields=%" PRIu64 " xor=%016" PRIx64
           " bytes=%" PRIu64 "\n",
           c.count, ok, err, fields, x, bytes);
    fprintf(stderr, "time_ns=%" PRIu64 "\n", t1 - t0);
    return 0;
  }

  if (mode != "full" && mode != "arena") {
    fprintf(stderr, "unknown mode %s\n", mode.c_str());
    return 64;
  }

  if (iters == 0) {
    auto m = NewMsg(type);
    for (size_t i = 0; i < c.count; i++)
      puts(m->ParseFromArray(c.msgs[i].p, (int)c.msgs[i].n) ? "ok" : "error");
    return 0;
  }

  uint64_t ok = 0, err = 0, sink = 0;
  uint64_t t0 = pb_now_ns();
  if (mode == "full") {
    auto m = NewMsg(type);
    for (long it = 0; it < iters; it++) {
      ok = err = 0;
      for (size_t i = 0; i < c.count; i++) {
        if (m->ParseFromArray(c.msgs[i].p, (int)c.msgs[i].n)) ok++; else err++;
      }
      sink += m->ByteSizeLong() & 1;  // keep the last parse observable
    }
  } else {
    for (long it = 0; it < iters; it++) {
      ok = err = 0;
      for (size_t i = 0; i < c.count; i++) {
        google::protobuf::Arena arena;
        Message* m = NewOnArena(&arena, is_varint);
        if (m->ParseFromArray(c.msgs[i].p, (int)c.msgs[i].n)) ok++; else err++;
      }
    }
  }
  uint64_t t1 = pb_now_ns();
  printf("msgs=%zu ok=%" PRIu64 " err=%" PRIu64 "\n", c.count, ok, err);
  fprintf(stderr, "time_ns=%" PRIu64 " sink=%" PRIu64 "\n", t1 - t0, sink);
  return 0;
}
