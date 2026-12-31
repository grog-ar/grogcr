#!/usr/bin/env bash
# Клиент под Debian 13 (ноутбук). Release, clang++.
# Отладка: BUILD_TYPE=Debug SANITIZE=1 ./build_client.sh
set -euo pipefail
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
IMAGE="${IMAGE:-debian13-build}"
BUILD_TYPE="${BUILD_TYPE:-Release}"
SANITIZE="${SANITIZE:-0}"
LTO="${LTO:-0}"
BUILD_DIR="${BUILD_DIR:-build-deb13-client-release}"
JOBS="${JOBS:-$(nproc)}"
command -v docker >/dev/null 2>&1 || { echo "docker не найден" >&2; exit 1; }
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
  echo "==> образ $IMAGE отсутствует, собираю"
  docker build -t "$IMAGE" "$ROOT"
fi
# -O3 -DNDEBUG для Release добавляет сам CMake.
FLAGS="-fcolor-diagnostics"
LINKFLAGS="-fuse-ld=lld"
if [[ "$LTO" == "1" ]]; then
  FLAGS+=" -flto=thin"
  LINKFLAGS+=" -flto=thin"
fi
if [[ "$SANITIZE" == "1" ]]; then
  FLAGS+=" -g3 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined"
  LINKFLAGS+=" -fsanitize=address,undefined"
fi
TTY=()
if [[ -t 1 ]]; then TTY=(-t); fi
dock() {
  docker run --rm "${TTY[@]}" \
    -u "$(id -u):$(id -g)" \
    -e HOME=/tmp \
    -v "$ROOT":/work -w /work \
    "$IMAGE" "$@"
}
dock cmake -S client -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
  -DCMAKE_C_COMPILER=clang \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_C_FLAGS="$FLAGS" \
  -DCMAKE_CXX_FLAGS="$FLAGS -D_GLIBCXX_ASSERTIONS=1" \
  -DCMAKE_EXE_LINKER_FLAGS="$LINKFLAGS" \
  -DCMAKE_SHARED_LINKER_FLAGS="$LINKFLAGS" \
  -DCMAKE_MODULE_LINKER_FLAGS="$LINKFLAGS" \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DCMAKE_COLOR_DIAGNOSTICS=ON
dock cmake --build "$BUILD_DIR" --parallel "$JOBS"
echo "==> готово: $BUILD_DIR/Grogar"