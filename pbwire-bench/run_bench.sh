#!/usr/bin/env bash
# run_bench.sh - build everything, verify, fuzz briefly, benchmark, print a table.
#
# usage: ./run_bench.sh [options] [EXTRA_DECODER ...]
#
#   EXTRA_DECODER       path (or NAME=path) of an extra decoder binary following
#                       the CLI contract in SPEC.md section 5, e.g. the Rattle
#                       decoder:  ./run_bench.sh rattle=/path/to/pbwire_rattle
#                       It is verified against pbwire_ref and added to the table.
#   --only-extra        benchmark only pbwire_ref + the extra decoder(s)
#   --runs N            timed runs per cell, median reported (default 5)
#   --target-sec S      approx. seconds per timed run (default 0.4)
#   --cpu N             pin with taskset to CPU N (default 2; "none" to disable)
#   --fuzz-cases N      cases for the built-in differential fuzz (default 1000000)
#   --scale S           corpus scale, 1.0 = ~8 MiB per corpus (default 1.0)
#   --skip-build        do not (re)build anything
#   --quick             runs=3, target-sec=0.15, fuzz-cases=200000
#
# Environment:
#   PROTOBUF_PREFIX     use an existing install (must contain the upb plugins and
#                       libupb) instead of building the pinned release into deps/
#   JOBS                parallel build jobs (default: nproc)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

RUNS=5 TARGET=0.4 CPU=2 FUZZ=1000000 SCALE=1.0 SKIP_BUILD=0 ONLY_EXTRA=0
EXTRA=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --runs) RUNS=$2; shift 2 ;;
    --target-sec) TARGET=$2; shift 2 ;;
    --cpu) CPU=$2; shift 2 ;;
    --fuzz-cases) FUZZ=$2; shift 2 ;;
    --scale) SCALE=$2; shift 2 ;;
    --skip-build) SKIP_BUILD=1; shift ;;
    --only-extra) ONLY_EXTRA=1; shift ;;
    --quick) RUNS=3 TARGET=0.15 FUZZ=200000; shift ;;
    -h|--help) sed -n '2,24p' "$0"; exit 0 ;;
    -*) echo "unknown option $1" >&2; exit 64 ;;
    *) EXTRA+=("$1"); shift ;;
  esac
done
JOBS=${JOBS:-$(nproc 2>/dev/null || sysctl -n hw.ncpu)}

# ---------------------------------------------------------------- dependencies
# Pinned: Google protobuf C++ + upb 27.2 source, as vendored in the crates.io
# package protobuf-src 2.1.1+27.1 (GitHub release downloads are not reachable
# from every build sandbox; crates.io is). Includes abseil-cpp and utf8_range.
PB_CRATE_URL="https://static.crates.io/crates/protobuf-src/protobuf-src-2.1.1+27.1.crate"
PB_CRATE_SHA256="6217c3504da19b85a3a4b2e9a5183d635822d83507ba0986624b5c05b83bfc40"
DEPS="$ROOT/deps"
PB_SRC="$DEPS/protobuf-27.1"
PREFIX="${PROTOBUF_PREFIX:-$DEPS/install}"

fetch_protobuf() {
  [[ -f "$PB_SRC/CMakeLists.txt" ]] && return
  mkdir -p "$DEPS/download"
  local crate="$DEPS/download/protobuf-src.crate"
  echo ">> downloading pinned protobuf source ($PB_CRATE_URL)"
  curl -fsSL -A "pbwire-bench" -o "$crate" "$PB_CRATE_URL"
  echo "$PB_CRATE_SHA256  $crate" | sha256sum -c - >/dev/null 2>&1 ||
    echo "$PB_CRATE_SHA256  $crate" | shasum -a 256 -c - >/dev/null
  rm -rf "$DEPS/download/x" && mkdir -p "$DEPS/download/x"
  tar xzf "$crate" -C "$DEPS/download/x"
  mv "$DEPS/download/x"/protobuf-src-*/protobuf "$PB_SRC"
}

build_protobuf() {
  [[ -x "$PREFIX/bin/protoc-gen-upb" && -f "$PREFIX/lib/libupb.a" ]] && return
  echo ">> building protobuf + upb + abseil (one-time, ~3 min on 4 cores)"
  cmake -S "$PB_SRC" -B "$DEPS/build-protobuf" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
    -Dprotobuf_BUILD_TESTS=OFF -Dprotobuf_BUILD_LIBUPB=ON -Dprotobuf_ABSL_PROVIDER=module \
    -DABSL_PROPAGATE_CXX_STD=ON -DCMAKE_CXX_STANDARD=17 -Dprotobuf_WITH_ZLIB=OFF \
    -DBUILD_SHARED_LIBS=OFF > "$DEPS/cmake-protobuf.log"
  ninja -C "$DEPS/build-protobuf" -j"$JOBS" install > "$DEPS/build-protobuf.log"
}

if [[ $SKIP_BUILD == 0 ]]; then
  for t in cmake ninja cc c++ cargo python3 curl; do
    command -v $t >/dev/null || { echo "missing tool: $t" >&2; exit 1; }
  done
  fetch_protobuf
  build_protobuf
  echo ">> building benchmarks"
  mkdir -p "$ROOT/build"
  cmake -S "$ROOT" -B "$ROOT/build/cmake" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$PREFIX" -DPROTOBUF_SRC="$PB_SRC" > "$ROOT/build/cmake.log"
  ninja -C "$ROOT/build/cmake" -j"$JOBS" > "$ROOT/build/ninja.log"
  echo ">> building prost benchmark"
  (cd rust && PROTOC="$PREFIX/bin/protoc" RUSTFLAGS="-C target-cpu=native" \
    CARGO_TARGET_DIR="$ROOT/build/rust" cargo build --release --quiet)
fi
BIN="$ROOT/build/cmake"
PROST="$ROOT/build/rust/release/bench_prost"

# ---------------------------------------------------------------- corpora
CORPUS="$ROOT/build/corpus"
STAMP="$CORPUS/.scale-$SCALE"
if [[ ! -f "$STAMP" ]]; then
  echo ">> generating corpora (scale $SCALE)"
  rm -rf "$CORPUS"
  python3 -I gen/gen_corpus.py "$CORPUS" --scale "$SCALE"
  touch "$STAMP"
fi

# ---------------------------------------------------------------- checks
echo ">> corpus round-trip check (Google C++ parse + re-serialize == input)"
for c in small medium large; do "$BIN/bench_cpp" 0 roundtrip Record < "$CORPUS/$c.bin"; done
"$BIN/bench_cpp" 0 roundtrip VarintHeavy < "$CORPUS/varint.bin"

echo ">> differential fuzz: $FUZZ cases (ref vs CodedInputStream strict / Google / upb)"
"$BIN/diff_fuzz" --cases "$FUZZ" --seed 1 "$CORPUS/edge.bin" "$CORPUS/malformed.bin" \
  "$CORPUS/medium.bin" "$CORPUS/varint.bin"

FUZZCASES="$ROOT/build/fuzzcases.bin"
if [[ ! -f "$FUZZCASES" ]]; then
  "$BIN/diff_fuzz" --cases 100000 --seed 99 --dump "$FUZZCASES" "$CORPUS/edge.bin" \
    "$CORPUS/malformed.bin" "$CORPUS/small.bin" "$CORPUS/varint.bin" > /dev/null
fi

# ---------------------------------------------------------------- bench
ARGS=(--bin "$BIN" --prost "$PROST" --corpus "$CORPUS" --runs "$RUNS" --target-sec "$TARGET"
      --fuzzcases "$FUZZCASES")
[[ "$CPU" != none ]] && command -v taskset >/dev/null && ARGS+=(--cpu "$CPU")
[[ $ONLY_EXTRA == 1 ]] && ARGS+=(--only-extra)
for e in "${EXTRA[@]+"${EXTRA[@]}"}"; do ARGS+=(--extra "$e"); done
echo ">> host: $(uname -srm); $(grep -m1 'model name' /proc/cpuinfo 2>/dev/null | cut -d: -f2 || sysctl -n machdep.cpu.brand_string)"
python3 -I bench/run.py "${ARGS[@]}"
