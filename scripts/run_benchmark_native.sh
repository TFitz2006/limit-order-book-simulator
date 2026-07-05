#!/usr/bin/env bash
# Build and run the 10M-message benchmark natively, recording hardware info.
# Usage:  bash scripts/run_benchmark_native.sh
# Output: results/benchmark_native.txt
# Requires: cmake + a C++20 compiler (macOS: xcode-select --install; brew install cmake)
set -euo pipefail
cd "$(dirname "$0")/.."

cmake -S . -B build-native -DCMAKE_BUILD_TYPE=Release -DLOB_BUILD_PYTHON=OFF -DLOB_BUILD_TESTS=OFF
cmake --build build-native --target lob_bench -j

mkdir -p results
./build-native/lob_bench 10000000 42 8 | tee results/benchmark_native.txt

{
  echo
  echo "--- hardware / toolchain ---"
  if [[ "$(uname)" == "Darwin" ]]; then
    sysctl -n machdep.cpu.brand_string
    echo "cores: $(sysctl -n hw.ncpu)  mem: $(($(sysctl -n hw.memsize) / 1073741824)) GB"
    sw_vers | tr '\n' ' '; echo
  else
    lscpu | grep -E "Model name|^CPU\(s\)" || true
  fi
  c++ --version | head -1
} >> results/benchmark_native.txt

echo
echo "Done. Results saved to results/benchmark_native.txt"
