// diff_fuzz.cc - differential fuzzer for the reference wire walker.
//
//   diff_fuzz [--cases N] [--seed S] [--save DIR] [--dump FILE] corpus.bin...
//
// --dump writes every generated input to FILE as a framed corpus, so that any
// external decoder (prost walk, a Rattle decoder) can be checked against
// pbwire_ref in ITER=0 verify mode.
//
// For every generated input it runs:
//   ref     pbwire_walk()                    (ref/pbwire_walk.h, the spec oracle)
//   strict  CodedInputStream walk + SPEC.md checks   -> MUST equal ref exactly
//   google  CodedInputStream walk, Google semantics  -> divergences classified
//   upb     upb wire-reader walk, upb semantics      -> divergences classified
// Inputs are pure random bytes, structured random fields (biased to corner
// cases), and mutations/splices of messages from the given corpora.
// Exit status 1 if ref and strict ever disagree.
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

extern "C" {
#include "pbwire_walk.h"
int upb_walk_extern(const uint8_t* p, size_t n, uint64_t out[3]);
}
#include "cis_walk.h"

using Bytes = std::vector<uint8_t>;

static std::mt19937_64 rng;
static uint64_t R(uint64_t n) { return n ? rng() % n : 0; }

static void put_varint(Bytes& b, uint64_t v) {
  while (v >= 0x80) {
    b.push_back((uint8_t)(v | 0x80));
    v >>= 7;
  }
  b.push_back((uint8_t)v);
}

// A varint with deliberately odd encodings: canonical, padded (non-canonical),
// exactly 10 bytes with arbitrary last byte, 11+ bytes, or truncated.
static void put_weird_varint(Bytes& b, uint64_t v) {
  switch (R(12)) {
    case 0: {  // padded to k bytes (non-canonical) if it fits
      Bytes t;
      put_varint(t, v);
      size_t k = t.size() + R(11 - t.size());
      if (k > 10) k = 10;
      for (size_t i = 0; i + 1 < k; i++) {
        b.push_back((uint8_t)((v & 0x7f) | 0x80));
        v >>= 7;
      }
      b.push_back((uint8_t)(v & 0x7f));
      return;
    }
    case 1:  // 10 bytes, last byte arbitrary (0x00..0xff)
      for (int i = 0; i < 9; i++) b.push_back((uint8_t)(0x80 | R(128)));
      b.push_back((uint8_t)R(256));
      return;
    case 2:  // 11..12 bytes
      for (int i = 0, k = 10 + (int)R(2); i < k; i++) b.push_back((uint8_t)(0x80 | R(128)));
      b.push_back((uint8_t)R(128));
      return;
    case 3:  // unterminated (truncation happens if this is at the end)
      for (int i = 0, k = 1 + (int)R(9); i < k; i++) b.push_back((uint8_t)(0x80 | R(128)));
      return;
    default:
      put_varint(b, v);
  }
}

static uint64_t interesting_u64() {
  static const uint64_t k[] = {0, 1, 2, 0x7f, 0x80, 0x3fff, 0x4000, 0x7fffffff, 0x80000000ull,
                               0xffffffffull, 0x100000000ull, 0x7fffffffffffffffull,
                               0x8000000000000000ull, 0xffffffffffffffffull};
  if (R(3) == 0) return k[R(sizeof(k) / sizeof(k[0]))];
  return rng() >> R(64);
}

static Bytes structured() {
  Bytes b;
  int nf = (int)R(12);
  for (int i = 0; i < nf; i++) {
    uint64_t field = R(5) == 0 ? R(3) : (R(4) == 0 ? (1ull << 29) - 1 - R(3) : 1 + R(30));
    if (R(40) == 0) field = (1ull << 29) + R(1000);  // tag > 32 bits
    static const uint64_t kWt[] = {0, 1, 2, 5};
    uint64_t wt = R(10) == 0 ? R(8) : kWt[R(4)];
    uint64_t tag = (field << 3) | wt;
    if (R(6) == 0) put_weird_varint(b, tag); else put_varint(b, tag);
    switch (wt) {
      case 0:
        if (R(4) == 0) put_weird_varint(b, interesting_u64()); else put_varint(b, interesting_u64());
        break;
      case 1:
        for (int k = 0; k < 8; k++) b.push_back((uint8_t)R(256));
        break;
      case 5:
        for (int k = 0; k < 4; k++) b.push_back((uint8_t)R(256));
        break;
      case 2: {
        uint64_t len = R(8) == 0 ? interesting_u64() : R(20);
        if (R(5) == 0) put_weird_varint(b, len); else put_varint(b, len);
        uint64_t have = R(6) == 0 ? R(len + 2) : len;  // sometimes short/long
        if (have > 64) have = 64;
        for (uint64_t k = 0; k < have; k++) b.push_back((uint8_t)R(256));
        break;
      }
      default:
        if (R(2)) b.push_back((uint8_t)R(256));
    }
  }
  if (R(8) == 0 && !b.empty()) b.resize(R(b.size()));
  return b;
}

static Bytes mutate(const Bytes& seed, const std::vector<Bytes>& pool) {
  Bytes b = seed;
  int nm = 1 + (int)R(4);
  for (int m = 0; m < nm; m++) {
    switch (R(9)) {
      case 0:
        if (!b.empty()) b[R(b.size())] ^= (uint8_t)(1u << R(8));
        break;
      case 1:
        if (!b.empty()) b[R(b.size())] = (uint8_t)R(256);
        break;
      case 2:
        if (!b.empty()) b.resize(R(b.size() + 1));
        break;
      case 3: {  // delete a range
        if (b.empty()) break;
        size_t a = R(b.size()), l = R(std::min<size_t>(16, b.size() - a) + 1);
        b.erase(b.begin() + a, b.begin() + a + l);
        break;
      }
      case 4: {  // insert a structured fragment at a random point
        Bytes f = structured();
        b.insert(b.begin() + R(b.size() + 1), f.begin(), f.end());
        break;
      }
      case 5: {  // append a weird varint field
        Bytes f;
        put_varint(f, (1 + R(20)) << 3 | R(8));
        put_weird_varint(f, interesting_u64());
        b.insert(b.end(), f.begin(), f.end());
        break;
      }
      case 6: {  // splice with another pool message
        const Bytes& o = pool[R(pool.size())];
        if (o.empty()) break;
        size_t cut = R(b.size() + 1), oc = R(o.size());
        b.resize(cut);
        b.insert(b.end(), o.begin() + oc, o.end());
        break;
      }
      case 7: {  // overwrite with 0xff / 0x80 run (long varints)
        if (b.empty()) break;
        size_t a = R(b.size());
        uint8_t v = R(2) ? 0xff : 0x80;
        for (size_t k = 0, l = 1 + R(12); k < l && a + k < b.size(); k++) b[a + k] = v;
        break;
      }
      default: {  // clobber a byte with a tag of random wire type
        if (b.empty()) break;
        b[R(b.size())] = (uint8_t)((1 + R(15)) << 3 | R(8));
      }
    }
  }
  if (b.size() > 4096) b.resize(4096);
  return b;
}

static bool load(const char* path, std::vector<Bytes>& out) {
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  uint8_t h[4];
  while (fread(h, 1, 4, f) == 4) {
    uint32_t n = h[0] | h[1] << 8 | h[2] << 16 | (uint32_t)h[3] << 24;
    Bytes b(n);
    if (n && fread(b.data(), 1, n, f) != n) break;
    if (n <= 4096) out.push_back(std::move(b));  // keep large ones out of the pool
  }
  fclose(f);
  return true;
}

struct Outcome {
  bool ok;
  uint64_t fields, x, bytes;
  bool operator==(const Outcome& o) const {
    return ok == o.ok && (!ok || (fields == o.fields && x == o.x && bytes == o.bytes));
  }
};

static std::string hex(const Bytes& b) {
  std::string s;
  char t[4];
  for (uint8_t c : b) {
    snprintf(t, sizeof t, "%02x", c);
    s += t;
  }
  return s;
}

static const char* ref_err_name(int e) {
  static const char* n[] = {"ok", "varint_trunc", "varint_long(>10B or 10th byte>1)",
                            "tag>0xFFFFFFFF", "field_zero", "wiretype_3/4/6/7",
                            "fixed_trunc", "len_past_end"};
  return e >= 0 && e <= 7 ? n[e] : "?";
}

struct Divergence {
  uint64_t count = 0;
  Bytes example;
};

int main(int argc, char** argv) {
  uint64_t cases = 1000000, seed = 1;
  const char* save = nullptr;
  FILE* dump = nullptr;
  std::vector<Bytes> pool;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--cases") && i + 1 < argc) cases = strtoull(argv[++i], 0, 10);
    else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = strtoull(argv[++i], 0, 10);
    else if (!strcmp(argv[i], "--save") && i + 1 < argc) save = argv[++i];
    else if (!strcmp(argv[i], "--dump") && i + 1 < argc) {
      dump = fopen(argv[++i], "wb");
      if (!dump) { perror("dump"); return 2; }
    }
    else if (!load(argv[i], pool)) { fprintf(stderr, "cannot read %s\n", argv[i]); return 2; }
  }
  if (pool.empty()) pool.push_back(Bytes{0x08, 0x01});
  rng.seed(seed);

  uint64_t ref_ok = 0, strict_mismatch = 0;
  uint64_t by_err[8] = {0};
  std::map<std::string, Divergence> div;  // "<oracle>: <description>" -> count/example
  auto note = [&](const std::string& k, const Bytes& b) {
    Divergence& d = div[k];
    if (d.count++ == 0 || b.size() < d.example.size()) d.example = b;
  };

  for (uint64_t c = 0; c < cases; c++) {
    Bytes in;
    uint64_t kind = R(10);
    if (kind == 0) {
      in.resize(R(48));
      for (auto& x : in) x = (uint8_t)R(256);
    } else if (kind <= 3) {
      in = structured();
    } else {
      in = mutate(pool[R(pool.size())], pool);
    }
    if (dump) {
      uint32_t n = (uint32_t)in.size();
      uint8_t h[4] = {(uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(n >> 16), (uint8_t)(n >> 24)};
      fwrite(h, 1, 4, dump);
      fwrite(in.data(), 1, n, dump);
    }
    // Copy into an exact-size heap buffer so ASan catches any over-read.
    uint8_t* buf = (uint8_t*)malloc(in.size() ? in.size() : 1);
    if (!in.empty()) memcpy(buf, in.data(), in.size());

    pbwire_result rr;
    int e = pbwire_walk(buf, in.size(), &rr);
    Outcome ref{e == PBWIRE_OK, rr.fields, rr.xor_, rr.bytes};
    if (!ref.ok) ref = Outcome{false, 0, 0, 0};
    by_err[e]++;
    if (ref.ok) ref_ok++;

    pbwire_result sr, gr;
    Outcome st{cis_walk(buf, in.size(), &sr, true), sr.fields, sr.xor_, sr.bytes};
    Outcome go{cis_walk(buf, in.size(), &gr, false), gr.fields, gr.xor_, gr.bytes};
    uint64_t u[3];
    Outcome up{upb_walk_extern(buf, in.size(), u) != 0, u[0], u[1], u[2]};

    if (!(st == ref)) {
      strict_mismatch++;
      note("STRICT MISMATCH", in);
      if (strict_mismatch <= 5)
        fprintf(stderr, "strict mismatch: ref=%d strict=%d input=%s\n", ref.ok, st.ok,
                hex(in).c_str());
    }
    struct { const char* name; const Outcome* o; } others[] = {{"google-cis", &go}, {"upb-wire", &up}};
    for (auto& o : others) {
      if (*o.o == ref) continue;
      std::string k = std::string(o.name) + ": ";
      if (ref.ok && !o.o->ok) k += "ref accepts, lib rejects";
      else if (!ref.ok && o.o->ok) k += std::string("lib accepts, ref rejects [") + ref_err_name(e) + "]";
      else k += "both accept, outputs differ";
      note(k, in);
    }
    free(buf);
  }

  if (dump) fclose(dump);
  printf("cases=%" PRIu64 " seed=%" PRIu64 " pool=%zu\n", cases, seed, pool.size());
  printf("ref accepted=%" PRIu64 " rejected=%" PRIu64 "\n", ref_ok, cases - ref_ok);
  for (int i = 1; i < 8; i++) printf("  ref reject %-34s %" PRIu64 "\n", ref_err_name(i), by_err[i]);
  printf("ref vs cis_strict mismatches: %" PRIu64 "\n", strict_mismatch);
  printf("divergences vs Google-semantics walkers (expected, see README):\n");
  if (div.empty()) printf("  none\n");
  for (auto& [k, d] : div) {
    std::string ex = hex(d.example);
    if (ex.size() > 80) ex = ex.substr(0, 80) + "...";
    printf("  %-62s %10" PRIu64 "   smallest: %s\n", k.c_str(), d.count, ex.c_str());
  }
  if (save) {
    for (auto& [k, d] : div) {
      std::string fn = std::string(save) + "/";
      for (char ch : k) fn += isalnum((unsigned char)ch) ? ch : '_';
      FILE* f = fopen((fn + ".bin").c_str(), "wb");
      if (!f) continue;
      uint32_t n = (uint32_t)d.example.size();
      uint8_t h[4] = {(uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(n >> 16), (uint8_t)(n >> 24)};
      fwrite(h, 1, 4, f);
      fwrite(d.example.data(), 1, n, f);
      fclose(f);
    }
  }
  return strict_mismatch ? 1 : 0;
}
