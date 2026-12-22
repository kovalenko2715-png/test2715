# The container of docs/specs/S102-prebuilt-engine-library.md AC4: docker/runtime.Dockerfile's no-compiler image
# (what a user's computer has: the editor's and the players' runtime libraries, Xvfb, Mesa) plus the CMake and
# Ninja a C++ game build runs, and still no compiler, assembler or linker at all. A build that succeeds in it used
# only the pinned Linux toolchain mounted at run time (tools/toolchains/check_nocompiler.sh).
# BASE: the runtime image (jasperengine/runtime-build:<tools/build.sh image-tag runtime>).
ARG BASE
FROM ${BASE}

ARG DEBIAN_FRONTEND=noninteractive
# CMake: the release docker/linux.Dockerfile pins, as Kitware's binary archive
ARG CMAKE_VERSION=4.4.5
ARG CMAKE_SHA256=ed85135c5a5135b45e50423cb406dea04ca3338da0b8ef3c9ede963559680be0
RUN apt-get update && apt-get install -y --no-install-recommends ninja-build zstd \
    && rm -rf /var/lib/apt/lists/* \
    && wget --tries=5 --waitretry=10 --timeout=60 --retry-connrefused --retry-on-http-error=429,500,502,503,504 -q -O /tmp/cmake.tar.gz \
        "https://github.com/Kitware/CMake/releases/download/v${CMAKE_VERSION}/cmake-${CMAKE_VERSION}-linux-x86_64.tar.gz" \
    && echo "${CMAKE_SHA256}  /tmp/cmake.tar.gz" | sha256sum -c - \
    && mkdir -p /opt/cmake && tar -xzf /tmp/cmake.tar.gz -C /opt/cmake --strip-components=1 && rm /tmp/cmake.tar.gz \
    && ln -s /opt/cmake/bin/cmake /opt/cmake/bin/ctest /usr/local/bin/ \
    && cmake --version | head -1 && ninja --version \
    && for tool in gcc g++ cc c++ cpp clang clang++ as ld ld.bfd ld.gold ld.lld; do \
           if command -v "$tool"; then echo "nocompiler: $tool is installed" >&2; exit 1; fi; \
       done
