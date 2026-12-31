#!/usr/bin/env bash
# Клиент под Windows: MSYS2 CLANG64, clang++ + Ninja, Release.
# Запускать в shell CLANG64 (не MSYS, не UCRT64 — смешивать окружения нельзя).
set -euo pipefail
if [[ "${MSYSTEM:-}" != "CLANG64" ]]; then
  echo "Нужен shell MSYS2 CLANG64 (сейчас MSYSTEM=${MSYSTEM:-не задан})" >&2
  exit 1
fi
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
BUILD_TYPE="${BUILD_TYPE:-Release}"
BUILD_DIR="${BUILD_DIR:-client/build-clang64-release}"
JOBS="${JOBS:-$(nproc)}"
LTO="${LTO:-0}"
# qml6d3d11sink в пакетах MSYS2 нет — без него видео на Windows не работает.
# Скрипт сам проверяет кэш и ABI-штамп (B38): после pacman -Syu с новым Qt
# плагин пересобирается, при актуальном кэше выходит сразу.
"$ROOT/tools/build_qt6d3d11_plugin.sh"
EXTRA=()
if [[ "$LTO" == "1" ]]; then
  EXTRA=(-DCMAKE_CXX_FLAGS=-flto=thin -DCMAKE_EXE_LINKER_FLAGS=-flto=thin)
fi
cd "$ROOT"
cmake -S client -B "$BUILD_DIR" -G Ninja \
  -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
  -DCMAKE_CXX_COMPILER=clang++ \
  "${EXTRA[@]}"
cmake --build "$BUILD_DIR" --parallel "$JOBS"
echo "==> готово: $BUILD_DIR/Grogar.exe"