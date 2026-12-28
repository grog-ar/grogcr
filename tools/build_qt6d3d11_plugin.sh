#!/usr/bin/env bash
# Плагин qml6d3d11sink для Windows: в пакетах MSYS2 его нет, собираем из исходников.
# Запускать в shell MSYS2 CLANG64. Результат кладётся в third_party/qt6d3d11/,
# откуда его подхватывает client/CMakeLists.txt.
set -euo pipefail

if [[ "${MSYSTEM:-}" != "CLANG64" ]]; then
    echo "Нужен shell MSYS2 CLANG64 (сейчас MSYSTEM=${MSYSTEM:-не задан})" >&2
    exit 1
fi

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="${GST_PLUGINS_BAD_VERSION:-$(pkg-config --modversion gstreamer-1.0)}"
TARBALL="gst-plugins-bad-$VERSION.tar.xz"
URL="https://gstreamer.freedesktop.org/src/gst-plugins-bad/$TARBALL"
SRC="$ROOT/third_party/gst-plugins-bad-$VERSION"
BUILD="$SRC/build-qt6d3d11"
OUT="$ROOT/third_party/qt6d3d11"

for tool in pkg-config meson ninja curl tar; do
    command -v "$tool" >/dev/null 2>&1 || { echo "$tool не найден" >&2; exit 1; }
done

mkdir -p "$ROOT/third_party"

if [[ ! -d "$SRC" ]]; then
    if [[ ! -f "$ROOT/third_party/$TARBALL" ]]; then
        echo "==> качаю $URL"
        curl -fL --retry 3 -o "$ROOT/third_party/$TARBALL.partial" "$URL"
        mv "$ROOT/third_party/$TARBALL.partial" "$ROOT/third_party/$TARBALL"
    fi
    echo "==> распаковываю $TARBALL"
    tar -C "$ROOT/third_party" -xf "$ROOT/third_party/$TARBALL"
fi

# Нативные meson/ninja не понимают MSYS-пути вида /t/..., отдаём им T:/...
SRC_WIN="$(cygpath -m "$SRC")"
BUILD_WIN="$(cygpath -m "$BUILD")"

if [[ ! -f "$BUILD/build.ninja" ]]; then
    echo "==> конфигурирую сборку только qt6d3d11"
    meson setup "$BUILD_WIN" "$SRC_WIN" \
        -Dbuildtype=release \
        -Dauto_features=disabled \
        -Dd3d11=enabled \
        -Dqt6d3d11=enabled \
        -Dqt-method=pkg-config \
        -Dd3d11-wgc=disabled \
        -Dd3d11-hlsl-precompile=disabled \
        -Dd3d-hlsl-precompile=disabled \
        -Dtests=disabled \
        -Dexamples=disabled \
        -Dintrospection=disabled \
        -Dnls=disabled \
        -Ddoc=disabled
fi

echo "==> собираю libgstqt6d3d11.dll"
ninja -C "$BUILD_WIN" ext/qt6d3d11/libgstqt6d3d11.dll

mkdir -p "$OUT"
cp -f "$BUILD/ext/qt6d3d11/libgstqt6d3d11.dll" "$OUT/"
echo "==> готово: $OUT/libgstqt6d3d11.dll"
