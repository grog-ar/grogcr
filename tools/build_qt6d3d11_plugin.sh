#!/usr/bin/env bash
# Плагин qml6d3d11sink для Windows: в пакетах MSYS2 его нет, собираем из исходников.
# Запускать в shell MSYS2 CLANG64. Результат кладётся в third_party/qt6d3d11/,
# откуда его подхватывает client/CMakeLists.txt.
# B38: sha256 тарбола, сверка имён meson-опций с исходниками, ABI-guard после
# pacman -Syu (штамп версий gstreamer/qt6-base рядом с dll), кэш собранной dll.
set -euo pipefail

if [[ "${MSYSTEM:-}" != "CLANG64" ]]; then
    echo "Нужен shell MSYS2 CLANG64 (сейчас MSYSTEM=${MSYSTEM:-не задан})" >&2
    exit 1
fi

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
# Версия плагина следует за gst-plugins-bad из MSYS2 (фолбэк — версия core).
VERSION="${GST_PLUGINS_BAD_VERSION:-$(pkg-config --modversion gstreamer-plugins-bad-1.0 2>/dev/null || pkg-config --modversion gstreamer-1.0)}"
QT_PKG="mingw-w64-clang-x86_64-qt6-base"
QT_VERSION="$(pacman -Q "$QT_PKG" 2>/dev/null | awk '{print $2}')"
[[ -n "$QT_VERSION" ]] || { echo "$QT_PKG не установлен (нужен для ABI-штампа)" >&2; exit 1; }
TARBALL="gst-plugins-bad-$VERSION.tar.xz"
URL="https://gstreamer.freedesktop.org/src/gst-plugins-bad/$TARBALL"
SRC="$ROOT/third_party/gst-plugins-bad-$VERSION"
BUILD="$SRC/build-qt6d3d11"
OUT="$ROOT/third_party/qt6d3d11"
DLL="$OUT/libgstqt6d3d11.dll"
STAMP="$DLL.stamp"

# B38: известные sha256 официальных тарболов (жёсткий пин поддержанных версий).
known_sha256() {
    case "$1" in
        1.28.10) echo "d1f977b31a955f2e4056bf76e4140aedb6514dd4ac6cf827677053b6778b37ae" ;;
        *) echo "" ;;
    esac
}

# Кэш валиден: dll на месте, штамп совпадает с текущими gstreamer и qt6-base.
# После pacman -Syu с новым Qt штамп не совпадёт — плагин пересоберётся (ABI).
if [[ -f "$DLL" && -f "$STAMP" ]]; then
    if grep -qx "GST_VERSION=$VERSION" "$STAMP" && grep -qx "QT_VERSION=$QT_VERSION" "$STAMP"; then
        echo "==> кэш qml6d3d11 актуален (gstreamer $VERSION, qt6-base $QT_VERSION)"
        exit 0
    fi
    echo "==> штамп qml6d3d11 не совпадает (pacman -Syu?) — пересобираю"
fi

for tool in pkg-config meson ninja curl tar sha256sum; do
    command -v "$tool" >/dev/null 2>&1 || { echo "$tool не найден" >&2; exit 1; }
done

mkdir -p "$ROOT/third_party"

# sha256: env-переопределение > известный хеш > официальный .sha256sum рядом.
SHA256="${GST_PLUGINS_BAD_SHA256:-$(known_sha256 "$VERSION")}"
if [[ -z "$SHA256" ]]; then
    echo "==> качаю официальный sha256 для $TARBALL"
    SHA256="$(curl -fsSL --retry 3 "$URL.sha256sum" | awk '{print $1}')"
fi
[[ "$SHA256" =~ ^[0-9a-f]{64}$ ]] || {
    echo "Не удалось получить sha256 для $TARBALL; задай GST_PLUGINS_BAD_SHA256" >&2; exit 1; }

verify_tarball() {
    printf '%s  %s\n' "$SHA256" "$ROOT/third_party/$TARBALL" | sha256sum -c - >/dev/null 2>&1
}

if [[ ! -f "$ROOT/third_party/$TARBALL" ]] || ! verify_tarball; then
    echo "==> качаю $URL"
    curl -fL --retry 3 -o "$ROOT/third_party/$TARBALL.partial" "$URL"
    mv "$ROOT/third_party/$TARBALL.partial" "$ROOT/third_party/$TARBALL"
    verify_tarball || { echo "ОШИБКА: sha256 скачанного $TARBALL не совпал — не распаковываю" >&2; exit 1; }
fi

if [[ ! -d "$SRC" ]]; then
    echo "==> распаковываю $TARBALL"
    tar -C "$ROOT/third_party" -xf "$ROOT/third_party/$TARBALL"
fi

# B38: сверка имён meson-опций с исходниками (upstream переименовывает опции;
# файл называется meson.options начиная с 1.26, раньше — meson_options.txt).
OPTFILE="$SRC/meson.options"
[[ -f "$OPTFILE" ]] || OPTFILE="$SRC/meson_options.txt"
[[ -f "$OPTFILE" ]] || { echo "В $SRC нет meson.options/meson_options.txt" >&2; exit 1; }
has_opt() { grep -Eq "option\([[:space:]]*'$1'" "$OPTFILE"; }

ARGS=(-Dbuildtype=release -Dauto_features=disabled)  # встроенные опции meson
for opt in d3d11=enabled qt6d3d11=enabled qt-method=pkg-config; do
    has_opt "${opt%%=*}" || {
        echo "ОШИБКА: обязательной опции ${opt%%=*} нет в $OPTFILE — сменилась раскладка тарбола" >&2; exit 1; }
    ARGS+=("-D$opt")
done
for opt in d3d11-wgc=disabled d3d11-hlsl-precompile=disabled d3d-hlsl-precompile=disabled \
           tests=disabled examples=disabled introspection=disabled nls=disabled doc=disabled; do
    if has_opt "${opt%%=*}"; then ARGS+=("-D$opt")
    else echo "    WARN: опции ${opt%%=*} нет в $VERSION — пропускаю"; fi
done

# Нативные meson/ninja не понимают MSYS-пути вида /t/..., отдаём им T:/...
SRC_WIN="$(cygpath -m "$SRC")"
BUILD_WIN="$(cygpath -m "$BUILD")"

if [[ ! -f "$BUILD/build.ninja" ]]; then
    echo "==> конфигурирую сборку только qt6d3d11"
    meson setup "$BUILD_WIN" "$SRC_WIN" "${ARGS[@]}"
fi

echo "==> собираю libgstqt6d3d11.dll"
ninja -C "$BUILD_WIN" ext/qt6d3d11/libgstqt6d3d11.dll

mkdir -p "$OUT"
cp -f "$BUILD/ext/qt6d3d11/libgstqt6d3d11.dll" "$OUT/"
{
    echo "GST_VERSION=$VERSION"
    echo "QT_VERSION=$QT_VERSION"
    echo "TARBALL_SHA256=$SHA256"
} > "$STAMP"
echo "==> готово: $DLL (gstreamer $VERSION, qt6-base $QT_VERSION)"