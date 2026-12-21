#!/usr/bin/env bash
# setup_desktop.sh: build Rattle, prove the pbwire decoder, and benchmark it against Google's
# protobuf C++, upb and prost. Meant for an x86-64 Ubuntu desktop with 32 GB of RAM.
#
# Layout it expects (this script sits next to the two project folders):
#   <dir>/setup_desktop.sh
#   <dir>/pbwire-rattle/     the Rattle decoder
#   <dir>/pbwire-bench/      the benchmark harness
#   <dir>/rattle/            created here: the Rattle checkout (pbwire-rattle points at ../rattle/rattle)
#
# Usage:
#   ./setup_desktop.sh            run every stage that hasn't finished yet (safe to re-run)
#   ./setup_desktop.sh STAGE      run one stage: preflight deps swap clone bootstrap prove bench
#
# The bootstrap stage takes 4 to 6 hours and can print nothing for an hour. Run this inside
# tmux or screen so closing the terminal doesn't stop it:  tmux new -s rattle ./setup_desktop.sh
# Logs go to <dir>/logs/. Finished stages leave a marker in <dir>/.done/.
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
RATTLE_REPO="https://github.com/anthropics/rattle"
RATTLE_COMMIT="3237c1496bb7566637d2bacf51c67d8c984d4e56"   # the commit pbwire was written against
SWAP_FILE="/swapfile-rattle"
LOGS="$DIR/logs"; DONE="$DIR/.done"
mkdir -p "$LOGS" "$DONE"

say()  { printf '\n\033[1m== %s\033[0m\n' "$*"; }
die()  { printf '\033[31mERROR:\033[0m %s\n' "$*" >&2; exit 1; }
done_mark() { touch "$DONE/$1"; }
is_done()   { [[ -f "$DONE/$1" ]]; }

stage_preflight() {
  say "Preflight checks"
  [[ "$(uname -s)" == Linux && "$(uname -m)" == x86_64 ]] || die "Rattle needs x86-64 Linux."
  grep -qw avx2 /proc/cpuinfo || die "This CPU has no AVX2, which Rattle requires."
  local mem_gib disk_gib
  mem_gib=$(awk '/MemTotal/ {printf "%d", $2/1048576}' /proc/meminfo)
  disk_gib=$(df -BG --output=avail "$DIR" | tail -1 | tr -dc 0-9)
  echo "cores: $(nproc)   RAM: ${mem_gib} GiB   free disk here: ${disk_gib} GiB"
  (( mem_gib >= 28 )) || die "Only ${mem_gib} GiB of RAM; the compiler bootstrap needs about 32."
  (( disk_gib >= 45 )) || die "Need at least 45 GiB free disk (16 GiB swap, Rattle ~10, Bazel cache, protobuf build)."
  (( $(nproc) >= 8 )) || echo "Note: fewer than 8 cores; the bootstrap will take well over 6 hours."
  [[ -d "$DIR/pbwire-rattle" && -d "$DIR/pbwire-bench" ]] || die "pbwire-rattle/ and pbwire-bench/ must sit next to this script."
  done_mark preflight
}

stage_deps() {
  say "Installing build tools (asks for sudo)"
  local apt=(sudo apt-get -o DPkg::Lock::Timeout=1800)
  "${apt[@]}" update
  local pkgs=(tmux build-essential git curl ca-certificates cmake ninja-build python3 clang util-linux)
  # libclang-rt-18-dev (libFuzzer for clang 18) exists on Ubuntu 24.04 but not 22.04, where plain
  # clang already ships libFuzzer. It is only needed for the optional fuzz target.
  if apt-cache show libclang-rt-18-dev >/dev/null 2>&1; then pkgs+=(libclang-rt-18-dev); fi
  "${apt[@]}" install -y "${pkgs[@]}"
  if ! command -v rustup >/dev/null && [[ ! -x "$HOME/.cargo/bin/rustup" ]]; then
    curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y --profile minimal
  fi
  # shellcheck disable=SC1091
  source "$HOME/.cargo/env"
  if ! command -v bazel >/dev/null; then
    sudo curl -fL -o /usr/local/bin/bazel \
      https://github.com/bazelbuild/bazelisk/releases/latest/download/bazelisk-linux-amd64
    sudo chmod +x /usr/local/bin/bazel
  fi
  bash --version | head -1
  done_mark deps
}

stage_swap() {
  # 32 GB of RAM is right at the bootstrap's limit; swap turns an out-of-memory kill into a slowdown.
  say "Swap"
  local total_gib
  total_gib=$(awk '/MemTotal|SwapTotal/ {s+=$2} END {printf "%d", s/1048576}' /proc/meminfo)
  if (( total_gib >= 44 )); then
    echo "RAM + swap is already ${total_gib} GiB; nothing to do."
  else
    echo "RAM + swap is ${total_gib} GiB; adding a 16 GiB swap file at $SWAP_FILE (removable afterwards:"
    echo "  sudo swapoff $SWAP_FILE && sudo rm $SWAP_FILE)"
    sudo fallocate -l 16G "$SWAP_FILE"
    sudo chmod 600 "$SWAP_FILE"
    sudo mkswap "$SWAP_FILE" >/dev/null
    sudo swapon "$SWAP_FILE"
  fi
  free -g
  done_mark swap
}

stage_clone() {
  say "Fetching Rattle at $RATTLE_COMMIT"
  if [[ ! -d "$DIR/rattle/.git" ]]; then
    git init -q "$DIR/rattle"
    git -C "$DIR/rattle" remote add origin "$RATTLE_REPO"
  fi
  git -C "$DIR/rattle" fetch --depth 1 origin "$RATTLE_COMMIT"
  git -C "$DIR/rattle" checkout -q FETCH_HEAD
  done_mark clone
}

stage_bootstrap() {
  say "Bootstrapping the Rattle compiler (4-6 h; log: $LOGS/bootstrap.log)"
  # shellcheck disable=SC1091
  source "$HOME/.cargo/env"
  (cd "$DIR/rattle/antt" && rustup target add x86_64-unknown-linux-musl)
  local start=$SECONDS
  (cd "$DIR/rattle/rattle" && ./bootstrap.sh) 2>&1 | tee "$LOGS/bootstrap.log"
  echo "bootstrap took $(( (SECONDS - start) / 60 )) minutes"
  [[ -x "$DIR/rattle/rattle/build/rattle" ]] || die "No build/rattle after bootstrap; see $LOGS/bootstrap.log"
  say "Smoke test (first run checks the standard library, ~5 min)"
  (cd "$DIR/rattle/rattle" && echo hello | bazel run //tests/programs/cat) 2>&1 | tee "$LOGS/smoke.log"
  done_mark bootstrap
}

stage_prove() {
  say "Proving pbwire (log: $LOGS/prove.log)"
  cd "$DIR/pbwire-rattle"
  local ok=1
  bazel build //pbwire 2>&1 | tee "$LOGS/prove.log" || ok=0
  if (( ok )); then
    bazel build //bench:bench //bench:bench.o3 2>&1 | tee -a "$LOGS/prove.log" || ok=0
  fi
  if (( ok )); then
    echo "PROVED: pbwire and the bench driver check." | tee "$DIR/PROOF_STATUS.txt"
  else
    {
      echo "NOT YET PROVED. Open goals (first 80 lines):"
      grep -E '^error|goal' "$LOGS/prove.log" | head -80
    } | tee "$DIR/PROOF_STATUS.txt"
    echo "Building the unproved binary so the benchmark can still run (clearly labeled)."
    bazel build //bench:bench.unproved 2>&1 | tee -a "$LOGS/prove.log"
  fi
  done_mark prove
}

stage_bench() {
  say "Benchmarking (log: $LOGS/bench.log)"
  # shellcheck disable=SC1091
  source "$HOME/.cargo/env"
  "$DIR/pbwire-rattle/tools/rustcheck/build.sh"
  local extra=("rustc_same_source=$DIR/pbwire-rattle/tools/rustcheck/out/bench_rustc")
  local bin="$DIR/pbwire-rattle/bazel-bin/bench"
  if grep -q '^PROVED' "$DIR/PROOF_STATUS.txt" 2>/dev/null; then
    extra+=("rattle_proved_o3=$bin/bench.o3")
  else
    extra+=("rattle_UNPROVED_o3=$bin/bench.unproved")
  fi
  (cd "$DIR/pbwire-bench" && ./run_bench.sh "${extra[@]}") 2>&1 | tee "$LOGS/bench.log"
  done_mark bench
  say "Done. Send back: $DIR/PROOF_STATUS.txt and $LOGS/bench.log (and prove.log if proofs failed)."
}

STAGES=(preflight deps swap clone bootstrap prove bench)
if [[ $# -ge 1 ]]; then
  [[ " ${STAGES[*]} " == *" $1 "* ]] || die "unknown stage '$1'; stages: ${STAGES[*]}"
  "stage_$1"
else
  for s in "${STAGES[@]}"; do
    if is_done "$s"; then echo "(skipping $s: already done; rm $DONE/$s to redo)"; else "stage_$s"; fi
  done
fi
