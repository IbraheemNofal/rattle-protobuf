#!/usr/bin/env bash
# Builds the decoder's Rattle source as plain Rust (contracts stripped) so its logic can be
# tested against ../pbwire-bench before the Rattle compiler exists. Proves nothing.
# Output: tools/rustcheck/out/bench_rustc
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"; root="$here/../.."
out="$here/out"; mkdir -p "$out"
python3 "$root/tools/strip_contracts.py" "$root/pbwire/src/lib.rt" > "$out/lib.rs"
python3 "$root/tools/strip_contracts.py" "$root/bench/src/main.rs" \
  | sed -e 's/\.next_bytes()/.next()/g' -e 's/parse_runs(arg)/parse_runs(arg.as_bytes())/' > "$out/main.rs"
flags=(--edition 2021 -C opt-level=3 -C target-cpu=native -C codegen-units=1 -C panic=abort -A unused)
rustc "${flags[@]}" --crate-type lib --crate-name pbwire "$out/lib.rs" -o "$out/libpbwire.rlib"
rustc "${flags[@]}" --crate-name bench_rustc "$out/main.rs" --extern pbwire="$out/libpbwire.rlib" -o "$out/bench_rustc"
echo "$out/bench_rustc"
