# Образ-компилятор Debian 13 (trixie) для клиента и сервера Grogar.
# B36: база запинена по digest multi-arch-индекса (тег debian:13, push 2026-12-20).
# Политика обновления: digest меняем осознанно, отдельным коммитом; после смены —
# пересборка образа и прогон сборки client+server+core+chat-demo и ctest.
# Новый digest: docker buildx imagetools inspect debian:13
FROM debian:13@sha256:db311a288aef4e4e0a3c2c1de9a948150774c7a16ac449fc117c899faff8902c

# Что запинено, а что плавает (B36):
#  - база: digest выше — фиксирована до явного обновления;
#  - apt-пакеты: плавают в пределах suite trixie (point-release двигает версии);
#    точный срез версий сохраняется в /opt/toolchain-versions.txt внутри образа;
#  - libdatachannel: тег v0.25.0 + сверка коммита ниже — фиксирован.
# Полная воспроизводимость через snapshot.debian.org сознательно не вводится:
# поддержка дороже, чем нужно прототипу (решение зафиксировано в AGENT_INFRA).
#
# libsqlite3-dev/libargon2-dev — зависимости ядра данных (core, волна 1);
# libqt6sql6-sqlite — Qt-драйвер SQLite для chat-demo и его тестов;
# debhelper/dpkg-dev/fakeroot — сборка .deb (packaging/build_deb.sh);
# python3 — scripts/stress_signaling.py и smoke сигналинга в CI.
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config git ca-certificates \
      clang lld llvm libclang-rt-dev \
      libssl-dev libsrtp2-dev \
      qt6-base-dev qt6-declarative-dev qt6-declarative-dev-tools \
      qt6-shadertools-dev qt6-websockets-dev libqt6sql6-sqlite \
      libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
      libgstreamer-plugins-bad1.0-dev \
      libxcb1-dev \
      libsqlite3-dev libargon2-dev \
      debhelper dpkg-dev fakeroot \
      python3 \
 && rm -rf /var/lib/apt/lists/* \
 && dpkg-query -W > /opt/toolchain-versions.txt

# Debian кладёт рантайм compiler-rt в lib/linux с суффиксом -x86_64, а clang ищет
# lib/<triple> без суффикса. Без этого моста -fsanitize=address,undefined не линкуется.
# B36: в sh нет nullglob — незакрытый glob дал бы битый симлинк, отсекаем проверкой.
RUN set -eux; \
    want="$(clang++ -print-runtime-dir)"; \
    have="$(dirname "$want")/linux"; \
    mkdir -p "$want"; \
    for f in "$have"/*-x86_64.*; do \
        [ -e "$f" ] || continue; \
        b="$(basename "$f")"; \
        ln -sf "$f" "$want/${b%-x86_64.*}.${b##*.}"; \
    done

# libdatachannel в репозиториях Debian нет — собираем из исходников.
# Статическая библиотека со встроенными libsrtp/libjuice/usrsctp: бинарник сервера
# переносится из контейнера в WSL без .so-зависимостей (нужны только libssl/libstdc++).
# --recursive обязателен: подмодули. NO_MEDIA=OFF (по умолчанию) — нужен транспорт RTP.
# B36: тег мог бы переехать — сверяем коммит v0.25.0 (af4d275e6a61…).
RUN git clone --depth 1 --branch v0.25.0 --recursive \
      https://github.com/paullouisageneau/libdatachannel.git /tmp/libdatachannel \
 && test "$(git -C /tmp/libdatachannel rev-parse HEAD)" = \
      "af4d275e6a61ba3da7ed83dec8d2edb63f51a2bc" \
 && cmake -S /tmp/libdatachannel -B /tmp/libdatachannel-build -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DBUILD_SHARED_LIBS=OFF \
      -DNO_EXAMPLES=ON -DNO_TESTS=ON \
      -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
 && cmake --build /tmp/libdatachannel-build \
 && cmake --install /tmp/libdatachannel-build \
 && rm -rf /tmp/libdatachannel /tmp/libdatachannel-build

WORKDIR /work