FROM debian:13

RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config git \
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

WORKDIR /work