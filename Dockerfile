FROM debian:13

RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config git ca-certificates \
      clang lld llvm libclang-rt-dev \
      libssl-dev libsrtp2-dev \
      qt6-base-dev qt6-declarative-dev qt6-declarative-dev-tools \
      qt6-shadertools-dev qt6-websockets-dev \
      libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
      libgstreamer-plugins-bad1.0-dev \
      libxcb1-dev \
 && rm -rf /var/lib/apt/lists/*

# Debian кладёт рантайм compiler-rt в lib/linux с суффиксом -x86_64, а clang ищет
# lib/<triple> без суффикса. Без этого моста -fsanitize=address,undefined не линкуется.
RUN set -eux; \
    want="$(clang++ -print-runtime-dir)"; \
    have="$(dirname "$want")/linux"; \
    mkdir -p "$want"; \
    for f in "$have"/*-x86_64.*; do \
        b="$(basename "$f")"; \
        ln -sf "$f" "$want/${b%-x86_64.*}.${b##*.}"; \
    done

# libdatachannel в репозиториях Debian нет — собираем из исходников.
# Статическая библиотека со встроенными libsrtp/libjuice/usrsctp: бинарник сервера
# переносится из контейнера в WSL без .so-зависимостей (нужны только libssl/libstdc++).
# --recursive обязателен: подмодули. NO_MEDIA=OFF (по умолчанию) — нужен транспорт RTP.
RUN git clone --depth 1 --branch v0.25.0 --recursive \
      https://github.com/paullouisageneau/libdatachannel.git /tmp/libdatachannel \
 && cmake -S /tmp/libdatachannel -B /tmp/libdatachannel-build -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DBUILD_SHARED_LIBS=OFF \
      -DNO_EXAMPLES=ON -DNO_TESTS=ON \
      -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
 && cmake --build /tmp/libdatachannel-build \
 && cmake --install /tmp/libdatachannel-build \
 && rm -rf /tmp/libdatachannel /tmp/libdatachannel-build

WORKDIR /work