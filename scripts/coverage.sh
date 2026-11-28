#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-/tmp/mongory-core-cov}"
MIN_LINE_COVERAGE="${MIN_LINE_COVERAGE:-0}"

if command -v xcrun >/dev/null 2>&1 && xcrun llvm-cov --version >/dev/null 2>&1; then
  LLVM_PROFDATA=(xcrun llvm-profdata)
  LLVM_COV=(xcrun llvm-cov)
else
  LLVM_PROFDATA=(llvm-profdata)
  LLVM_COV=(llvm-cov)
fi

rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR/prof"

CMAKE_ARGS=(
  -S "$ROOT_DIR"
  -B "$BUILD_DIR/build"
  -DCMAKE_BUILD_TYPE=Debug
  -DCMAKE_C_COMPILER=clang
  "-DCMAKE_C_FLAGS=-fprofile-instr-generate -fcoverage-mapping -O0 -g"
  "-DCMAKE_EXE_LINKER_FLAGS=-fprofile-instr-generate -fcoverage-mapping"
  -DBUILD_BENCHMARKS=OFF
)
if [ -n "${MONGORY_SPEC_DIR:-}" ]; then
  CMAKE_ARGS+=("-DMONGORY_SPEC_DIR=${MONGORY_SPEC_DIR}")
fi

cmake "${CMAKE_ARGS[@]}"
cmake --build "$BUILD_DIR/build" -j4
LLVM_PROFILE_FILE="$BUILD_DIR/prof/%p-%m.profraw" ctest --test-dir "$BUILD_DIR/build" --output-on-failure

"${LLVM_PROFDATA[@]}" merge -sparse "$BUILD_DIR/prof"/*.profraw -o "$BUILD_DIR/merged.profdata"

BINARIES=()
for bin in "$BUILD_DIR/build/bin"/mongory_*; do
  [ -x "$bin" ] || continue
  BINARIES+=("$bin")
done

FIRST_BIN="${BINARIES[0]}"
EXTRA_OBJS=()
for bin in "${BINARIES[@]:1}"; do
  EXTRA_OBJS+=("-object=$bin")
done

REPORT="$("${LLVM_COV[@]}" report -instr-profile="$BUILD_DIR/merged.profdata" \
  "$FIRST_BIN" "${EXTRA_OBJS[@]}" \
  "$ROOT_DIR/src/foundations" "$ROOT_DIR/src/matchers")"
echo "$REPORT"

if [ -n "${LCOV_OUT:-}" ]; then
  "${LLVM_COV[@]}" export -format=lcov -instr-profile="$BUILD_DIR/merged.profdata" \
    "$FIRST_BIN" "${EXTRA_OBJS[@]}" \
    "$ROOT_DIR/src/foundations" "$ROOT_DIR/src/matchers" \
    | sed "s|^SF:${ROOT_DIR}/|SF:|" > "$LCOV_OUT"
fi

if [ "$MIN_LINE_COVERAGE" != "0" ]; then
  LINE_PCT="$(echo "$REPORT" | awk '/^TOTAL/{gsub(/%/,"",$10); print $10}')"
  awk -v actual="$LINE_PCT" -v min="$MIN_LINE_COVERAGE" 'BEGIN {
    if (actual + 0 < min + 0) {
      printf "ERROR: C line coverage %.2f%% is below threshold %.2f%%\n", actual, min > "/dev/stderr";
      exit 1;
    }
  }'
fi
