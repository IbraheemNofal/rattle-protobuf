#!/usr/bin/env bash
# Coverage-guided differential fuzzing with libFuzzer + ASan + UBSan:
# pbwire_ref vs the strict CodedInputStream walker. Needs clang with the
# libFuzzer runtime (Ubuntu: apt install clang libclang-rt-18-dev) and the
# protobuf install built by run_bench.sh.
#   fuzz/run_libfuzzer.sh [SECONDS]   (default 180)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SECS=${1:-180}
CC=clang CXX=clang++ cmake -S "$ROOT" -B "$ROOT/build/cmake-fuzz" -G Ninja \
  -DCMAKE_PREFIX_PATH="${PROTOBUF_PREFIX:-$ROOT/deps/install}" \
  -DPROTOBUF_SRC="$ROOT/deps/protobuf-27.1" -DPBWIRE_LIBFUZZER=ON -DPBWIRE_NATIVE=OFF >/dev/null
ninja -C "$ROOT/build/cmake-fuzz" lf_diff >/dev/null
SEEDS="$ROOT/build/lf-seeds"; mkdir -p "$SEEDS" "$ROOT/build/lf-corpus"
python3 -I - "$ROOT/build/corpus" "$SEEDS" <<'PY'
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
for name, lim in (("edge", 999), ("malformed", 999), ("small", 50), ("medium", 50), ("varint", 50)):
    d = open(f"{src}/{name}.bin", "rb").read(); p = k = 0
    while p < len(d) and k < lim:
        (n,) = struct.unpack_from("<I", d, p)
        open(f"{dst}/{name}_{k}", "wb").write(d[p + 4:p + 4 + n]); p += 4 + n; k += 1
PY
"$ROOT/build/cmake-fuzz/lf_diff" -max_total_time="$SECS" -max_len=4096 -print_final_stats=1 \
  "$ROOT/build/lf-corpus" "$SEEDS" 2>&1 | grep -E "stat::|MISMATCH|ERROR|SUMMARY|DONE"
