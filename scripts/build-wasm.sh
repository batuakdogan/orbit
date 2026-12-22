#!/usr/bin/env bash
# Run from the checkout root. Only --install-sdk downloads the compiler.
set -eo pipefail
export EMSDK_NUM_CORES=2 EMCC_CORES=2 BINARYEN_CORES=2
sdk=build/emsdk
if [[ $# == 1 && $1 == --install-sdk ]]; then
  # The individual ARM64/x86-64 release tool uses the existing Node and Python.
  command -v node >/dev/null
  command -v python3 >/dev/null
  git clone --depth 1 --branch 7.0.5 https://github.com/emscripten-core/emsdk.git "$sdk"
  test "$(git -C "$sdk" rev-parse HEAD)" = 5ae2b4675db7bf3f066f9b2c74f6e45837e2c0dd
  tool=releases-0c579737e35d4ae5609d3984dbda51ac113f7dff-64bit
  "$sdk/emsdk" install "$tool"
  "$sdk/emsdk" activate "$tool"
elif [[ $# != 0 ]]; then
  echo "usage: bash scripts/build-wasm.sh [--install-sdk]" >&2
  exit 2
fi

if [[ -f "$sdk/emsdk_env.sh" ]]; then
  source "$sdk/emsdk_env.sh"
fi
emcc --version | grep -F ' 7.0.5 ' || { echo "Expected Emscripten 7.0.5" >&2; exit 1; }
args=()
json="$PWD/build/release/_deps/nlohmann_json-src"
if [[ -f "$json/CMakeLists.txt" ]]; then
  args+=("-DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=$json")
fi
emcmake cmake -S . -B build/wasm -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DORBIT_BUILD_WASM=ON -DORBIT_BUILD_NATIVE_RUNTIME=OFF "${args[@]}"
cmake --build build/wasm --parallel 2
