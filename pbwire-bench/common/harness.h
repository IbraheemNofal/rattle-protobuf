/* harness.h - shared corpus loading / timing for the C and C++ benchmarks.
 * Implements the decoder CLI contract in SPEC.md section 5. */
#ifndef PBWIRE_HARNESS_H
#define PBWIRE_HARNESS_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
  const uint8_t *p;
  size_t n;
} pb_msg;

typedef struct {
  uint8_t *buf;
  size_t buf_len;
  pb_msg *msgs;
  size_t count;
} pb_corpus;

static inline uint64_t pb_now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* Reads all of stdin and splits it into u32-LE-length-prefixed frames.
 * Exits with status 2 if the framing itself is broken. */
static inline void pb_load_stdin(pb_corpus *c) {
  size_t cap = 1 << 20, len = 0;
  uint8_t *buf = (uint8_t *)malloc(cap);
  for (;;) {
    if (len == cap) {
      cap *= 2;
      buf = (uint8_t *)realloc(buf, cap);
    }
    size_t got = fread(buf + len, 1, cap - len, stdin);
    if (got == 0) break;
    len += got;
  }
  size_t mcap = 1024, count = 0, pos = 0;
  pb_msg *msgs = (pb_msg *)malloc(mcap * sizeof(pb_msg));
  while (pos < len) {
    if (len - pos < 4) {
      fprintf(stderr, "corpus framing error: partial length prefix at %zu\n", pos);
      exit(2);
    }
    uint32_t m = (uint32_t)buf[pos] | ((uint32_t)buf[pos + 1] << 8) |
                 ((uint32_t)buf[pos + 2] << 16) | ((uint32_t)buf[pos + 3] << 24);
    pos += 4;
    if (m > len - pos) {
      fprintf(stderr, "corpus framing error: frame at %zu overruns file\n", pos - 4);
      exit(2);
    }
    if (count == mcap) {
      mcap *= 2;
      msgs = (pb_msg *)realloc(msgs, mcap * sizeof(pb_msg));
    }
    msgs[count].p = buf + pos;
    msgs[count].n = m;
    count++;
    pos += m;
  }
  c->buf = buf;
  c->buf_len = len;
  c->msgs = msgs;
  c->count = count;
}

static inline size_t pb_payload_bytes(const pb_corpus *c) {
  size_t s = 0;
  for (size_t i = 0; i < c->count; i++) s += c->msgs[i].n;
  return s;
}

static inline long pb_parse_iters(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: %s ITERATIONS < corpus.bin   (0 = per-message verify mode)\n", argv[0]);
    exit(64);
  }
  char *end;
  long it = strtol(argv[1], &end, 10);
  if (*end || it < 0) {
    fprintf(stderr, "bad iteration count\n");
    exit(64);
  }
  return it;
}

#endif
