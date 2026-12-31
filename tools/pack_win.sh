#!/usr/bin/env bash
# Переносимая папка Windows-клиента (dist/Grogar-win) для машины без MSYS2.
# Запускать в shell MSYS2 CLANG64 после ./build_win.sh.
# INCLUDE_GPL=0 — без x264 и FFmpeg-декодеров (GPL); останется openh264/dav1d.
set -euo pipefail
shopt -s nullglob
if [[ "${MSYSTEM:-}" != "CLANG64" ]]; then
  echo "Нужен shell MSYS2 CLANG64 (сейчас MSYSTEM=${MSYSTEM:-не задан})" >&2
  exit 1
fi
ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/client/build-clang64-release}"
DIST="${DIST:-$ROOT/dist/Grogar-win}"
INCLUDE_GPL="${INCLUDE_GPL:-1}"

if [[ ! -f "$BUILD_DIR/Grogar.exe" || ! -f "$BUILD_DIR/GrogarWgcHelper.exe" ]]; then
  echo "Нет сборки в $BUILD_DIR — сначала ./build_win.sh" >&2
  exit 1
fi

PREFIX="$(cygpath -u "$(pkg-config --variable=prefix gstreamer-1.0)")"
PLUGDIR="$(cygpath -u "$(pkg-config --variable=pluginsdir gstreamer-1.0)")"

rm -rf "$DIST"
mkdir -p "$DIST/gst-plugins"
cp "$BUILD_DIR/Grogar.exe" "$BUILD_DIR/GrogarWgcHelper.exe" "$DIST/"
cp "$PREFIX/libexec/gstreamer-1.0/gst-plugin-scanner.exe" "$DIST/"

echo "==> плагины GStreamer (по элементам из кода клиента)"
ELEMENTS=(
  queue capsfilter appsrc typefind videoconvert videoscale
  mfvideosrc d3d11screencapturesrc d3d11download d3d11ipcsrc d3d11ipcsink
  h264parse h265parse av1parse
  rtph264pay rtph264depay rtph265pay rtph265depay rtpav1pay rtpav1depay
  webrtcbin dtlsenc dtlsdec srtpenc srtpdec nicesrc nicesink
  rtpbin rtpjitterbuffer rtpsession rtpssrcdemux rtpfunnel rtpstorage
  rtprtxsend rtprtxreceive rtprtxqueue rtpredenc rtpreddec rtpulpfecenc rtpulpfecdec
  openh264enc openh264dec dav1ddec
)
if [[ "$INCLUDE_GPL" == "1" ]]; then
  ELEMENTS+=(x264enc avdec_h264 avdec_h265 avdec_av1)
fi
for e in "${ELEMENTS[@]}"; do
  if ! info="$(gst-inspect-1.0 "$e" 2>/dev/null | tr -d '\r')"; then
    echo "    WARN: элемент $e не зарегистрирован — пропускаю"
    continue
  fi
  # gst-inspect печатает "Filename" БЕЗ двоеточия, значение отделено пробелами.
  f="$(printf '%s\n' "$info" | sed -n 's/^[[:space:]]*Filename[[:space:]][[:space:]]*//p')"
  if [[ -z "$f" ]]; then
    echo "ОШИБКА: gst-inspect для $e отработал, но строку Filename разобрать не удалось" >&2
    exit 1
  fi
  cp -u "$(cygpath -u "$f")" "$DIST/gst-plugins/"
done

# Аппаратные семейства регистрируют элементы только при наличии драйвера,
# поэтому gst-inspect на машине без нужного GPU их не найдёт — кладём DLL целиком.
for pat in nvcodec qsv amfcodec mediafoundation d3d11; do
  for f in "$PLUGDIR"/*"$pat"*.dll; do
    cp -u "$f" "$DIST/gst-plugins/"
  done
done

# Самосборный qml6d3d11sink (CMake уже копирует его в $BUILD_DIR/gst-plugins).
cp "$BUILD_DIR/gst-plugins/libgstqt6d3d11.dll" "$DIST/gst-plugins/"

# typefindfunctions не содержит элементов — цикл по ELEMENTS его не копирует.
cp -u "$PLUGDIR/libgsttypefindfunctions.dll" "$DIST/gst-plugins/"

echo "==> Qt (windeployqt)"
WDQ="$(command -v windeployqt-qt6 || command -v windeployqt || true)"
if [[ -z "$WDQ" ]]; then
  echo "windeployqt не найден (пакет mingw-w64-clang-x86_64-qt6-base)" >&2
  exit 1
fi
# Предупреждения про org.freedesktop.gstreamer.* ожидаемы: QML-тип регистрирует
# сам плагин GStreamer в рантайме, qmldir для него не нужен.
"$WDQ" --release --no-translations --qmldir "$ROOT/client" --dir "$DIST" "$DIST/Grogar.exe"

echo "==> зависимости DLL (замыкание ldd по /clang64/bin)"
while :; do
  added=0
  while IFS= read -r bin; do
    while IFS= read -r dep; do
      base="$(basename "$dep")"
      if [[ ! -f "$DIST/$base" ]]; then
        cp "$dep" "$DIST/"
        added=1
      fi
    done < <(ldd "$bin" 2>/dev/null | awk '/\/clang64\/bin\//{print $3}')
  done < <(find "$DIST" -type f \( -name '*.exe' -o -name '*.dll' \))
  if [[ "$added" == 0 ]]; then break; fi
done

echo "==> проверка обязательных плагинов"
REQUIRED=(
  libgstcoreelements.dll libgstapp.dll libgstvideoconvertscale.dll
  libgsttypefindfunctions.dll libgstrtp.dll libgstrtpmanager.dll
  libgstvideoparsersbad.dll libgstwebrtc.dll libgstdtls.dll libgstsrtp.dll
  libgstnice.dll libgstmediafoundation.dll libgstd3d11.dll
  libgstopenh264.dll libgstdav1d.dll libgstqt6d3d11.dll
)
if [[ "$INCLUDE_GPL" == "1" ]]; then
  REQUIRED+=(libgstx264.dll libgstlibav.dll)
fi
missing=0
for dll in "${REQUIRED[@]}"; do
  if [[ ! -f "$DIST/gst-plugins/$dll" ]]; then
    echo "ОШИБКА: в пакете нет $dll" >&2
    missing=1
  fi
done
if [[ "$missing" == "1" ]]; then
  echo "Пакет неполный — не раздавай его. Пришли полный вывод скрипта." >&2
  exit 1
fi

echo "==> лицензии"
mkdir -p "$DIST/licenses"
for p in qt6-base qt6-declarative qt6-shadertools qt6-websockets \
         gstreamer gst-plugins-base gst-plugins-good gst-plugins-bad \
         gst-plugins-bad-libs gst-libav libnice glib2 ffmpeg libx264 x265 \
         openh264 dav1d libsrtp openssl gnutls; do
  if [[ -d "$PREFIX/share/licenses/$p" ]]; then
    cp -r "$PREFIX/share/licenses/$p" "$DIST/licenses/"
  fi
done

cat > "$DIST/run.bat" <<'BAT'
@echo off
setlocal
cd /d "%~dp0"
set "PATH=%~dp0;%PATH%"
rem Только наши плагины: чужой установленный GStreamer не должен вмешиваться.
set "GST_PLUGIN_PATH=%~dp0gst-plugins"
set "GST_PLUGIN_SYSTEM_PATH=%~dp0gst-plugins"
set "GST_PLUGIN_SCANNER=%~dp0gst-plugin-scanner.exe"
set "GST_REGISTRY=%LOCALAPPDATA%\Grogar\gst-registry.bin"
"%~dp0Grogar.exe" %*
endlocal
BAT

echo "==> готово: $DIST"
du -sh "$DIST"
echo "    Заzipуй папку и отправь; получатель распаковывает и запускает run.bat."
if [[ "$INCLUDE_GPL" == "1" ]]; then
  echo "    ВНИМАНИЕ: в пакете GPL-компоненты (x264; ffmpeg MSYS2 собран с GPL)."
fi