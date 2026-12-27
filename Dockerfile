FROM debian:13

RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config git \
      clang lld llvm \
      libssl-dev libsrtp2-dev \
      qt6-base-dev qt6-declarative-dev qt6-declarative-dev-tools \
      qt6-shadertools-dev qt6-websockets-dev \
      libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
      libgstreamer-plugins-bad1.0-dev \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /work