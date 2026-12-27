#!/bin/bash
# Generates a Clang source-based code coverage report for manual reach audits.
# Usage: scripts/coverage.sh [ctest arguments...]
# Example: scripts/coverage.sh -R '^test_lang_runner$'
set -euo pipefail
cd "$(dirname "$0")/.."

export CXX="${CXX:-clang++-21}"
profdata="$(command -v llvm-profdata-21 || command -v llvm-profdata)"
llvm_cov="$(command -v llvm-cov-21 || command -v llvm-cov)"
if [[ -z "$profdata" || -z "$llvm_cov" ]]; then
  echo "error: llvm-profdata and llvm-cov are required for coverage reports" >&2
  exit 1
fi

cmake --preset coverage
cmake --build --preset coverage

profdir="$PWD/build/coverage/profiles"
rm -rf "$profdir"
mkdir -p "$profdir"

ctest_args=("$@")
if [[ $# -eq 0 ]]; then
  ctest_args=(-j "$(nproc)")
fi

LLVM_PROFILE_FILE="$profdir/%p-%m.profraw" ctest --preset coverage "${ctest_args[@]}"

merged="$profdir/merged.profdata"
"$profdata" merge -sparse "$profdir"/*.profraw -o "$merged"

# Collect all built executables under build/coverage for a unified report.
objects=()
while IFS= read -r -d '' bin; do
  if [[ -x "$bin" && ! -d "$bin" ]]; then
    if [[ ${#objects[@]} -eq 0 ]]; then
      objects+=("$bin")
    else
      objects+=(-object "$bin")
    fi
  fi
done < <(find "$PWD/build/coverage/tools" "$PWD/build/coverage/tests" -maxdepth 3 -type f -executable -print0 2> /dev/null)

"$llvm_cov" report \
  -instr-profile="$merged" \
  -ignore-filename-regex='(^|/)(tests|_deps|build)/' \
  "${objects[@]}"
