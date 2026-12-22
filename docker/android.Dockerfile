# Android build image: JDK 21 plus the SDK pieces the Gradle project needs.
FROM eclipse-temurin:21-jdk-jammy

ARG DEBIAN_FRONTEND=noninteractive
ARG CMDLINE_TOOLS=9862592

# apt retries a one-off network failure (apt-retries.conf); wget and sdkmanager below have their own
COPY apt-retries.conf /etc/apt/apt.conf.d/80-retries

# nasm: dav1d's asm for the x86_64 ABI (the NDK assembles the arm .S files itself)
RUN apt-get update && apt-get install -y --no-install-recommends unzip wget git ccache nasm \
    && rm -rf /var/lib/apt/lists/* \
    && git config --system --add safe.directory '*'

ENV ANDROID_HOME=/opt/android-sdk
ENV ANDROID_SDK_ROOT=/opt/android-sdk
ENV PATH=$PATH:/opt/android-sdk/cmdline-tools/latest/bin

RUN mkdir -p $ANDROID_HOME/cmdline-tools \
    && wget --tries=5 --waitretry=10 --timeout=60 --retry-connrefused --retry-on-http-error=429,500,502,503,504 -q \
        https://dl.google.com/android/repository/commandlinetools-linux-${CMDLINE_TOOLS}_latest.zip -O /tmp/tools.zip \
    && unzip -q /tmp/tools.zip -d $ANDROID_HOME/cmdline-tools \
    && mv $ANDROID_HOME/cmdline-tools/cmdline-tools $ANDROID_HOME/cmdline-tools/latest \
    && rm /tmp/tools.zip \
    && yes | sdkmanager --licenses >/dev/null \
    # (sdkmanager has no retry of its own: up to 5 tries, pausing 10 s longer each time)
    && for try in 1 2 3 4 5; do \
        sdkmanager "platform-tools" "platforms;android-36" "build-tools;36.0.0" >/dev/null && break; \
        [ "$try" -lt 5 ] || exit 1; echo "sdkmanager failed (try $try of 5); retrying" >&2; sleep $((try * 10)); \
    done \
    && chmod -R a+rwX $ANDROID_HOME

# The NDK and CMake engine/workspaces/androidstudio/app/build.gradle pins (ndkVersion,
# externalNativeBuild.cmake.version): a fresh container downloads neither
# (tools/ci/check_android_image.sh, which tools/build.sh android runs, keeps the two in step).
# A layer of its own, so the SDK layer above stays cached.
ARG ANDROID_NDK=28.2.13676358
ARG ANDROID_CMAKE=3.22.1
RUN for try in 1 2 3 4 5; do \
        sdkmanager "ndk;${ANDROID_NDK}" "cmake;${ANDROID_CMAKE}" >/dev/null && break; \
        [ "$try" -lt 5 ] || exit 1; echo "sdkmanager failed (try $try of 5); retrying" >&2; sleep $((try * 10)); \
    done \
    # The build runs as the host user; anything else AGP needs it installs here.
    && chmod -R a+rwX $ANDROID_HOME

# eMudhra intermediate CA compromise (October 2026): ca-certificates 20260816 distrusts
# "emSign ECC Root CA - G3". Temurin keeps its own keystore, which still trusts the root
# before 21.0.13, so it is removed there too. The build fails while either still trusts it.
ARG EMSIGN_G3_ALIAS="cn_emsign_ecc_root_ca__g3,o_emudhra_technologies_limited,ou_emsign_pki,c_in [jdk]"
RUN apt-get update && apt-get install -y --no-install-recommends --only-upgrade ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && ! test -e /etc/ssl/certs/emSign_ECC_Root_CA_-_G3.pem \
    && if keytool -list -cacerts -storepass changeit -alias "$EMSIGN_G3_ALIAS" >/dev/null 2>&1; then \
        keytool -delete -cacerts -storepass changeit -alias "$EMSIGN_G3_ALIAS"; \
    fi \
    && ! keytool -list -cacerts -storepass changeit | grep -qi 'emsign_ecc_root_ca__g3'

# The editor's runtime libraries (X11, GL, D-Bus) and python3 (the player packaging), so the editor built in docker/linux.Dockerfile
# can make a prebuilt Android build here, with this image's SDK and JDK and no NDK or Gradle
# (S30 R13; the emulator check of a prebuilt APK). A layer of its own, after every other one.
RUN apt-get update && apt-get install -y --no-install-recommends \
        libx11-6 libxcursor1 libxi6 libxrandr2 libxext6 libxkbcommon0 libwayland-client0 libwayland-cursor0 \
        libwayland-egl1 libgl1 libegl1 libgl1-mesa-dri libvulkan1 libdbus-1-3 dbus xvfb xauth python3 \
    && rm -rf /var/lib/apt/lists/* && dbus-uuidgen > /etc/machine-id

# qemu-user: runs the noise golden tool's ARM builds without KVM (tools/noise/cross_check.sh, T2 R41),
# so the arm64-v8a and armeabi-v7a rows can be checked on an x86-64 host. A layer of its own, last.
RUN apt-get update && apt-get install -y --no-install-recommends qemu-user-static gcc-aarch64-linux-gnu g++-aarch64-linux-gnu \
        gcc-arm-linux-gnueabihf g++-arm-linux-gnueabihf \
    && rm -rf /var/lib/apt/lists/*

# ccache 4.14.3 (matching docker/linux.Dockerfile and tools/ci/ccache_windows.sh) for remote HTTP storage.
ARG CCACHE_VERSION=4.14.3
ARG CCACHE_SHA256=e4583fd653b794a480b9915358679a75cdd7a7010dd865eaf4cbdc61e665a3f0
RUN wget --tries=5 --waitretry=10 --timeout=60 --retry-connrefused --retry-on-http-error=429,500,502,503,504 -q \
        -O /tmp/ccache.tar.gz \
        "https://github.com/ccache/ccache/releases/download/v${CCACHE_VERSION}/ccache-${CCACHE_VERSION}-linux-x86_64-musl-static.tar.gz" \
    && echo "${CCACHE_SHA256}  /tmp/ccache.tar.gz" | sha256sum -c - \
    && tar -xzf /tmp/ccache.tar.gz -C /tmp \
    && install -m 0755 "/tmp/ccache-${CCACHE_VERSION}-linux-x86_64-musl-static/ccache" /usr/local/bin/ccache \
    && rm -rf /tmp/ccache.tar.gz "/tmp/ccache-${CCACHE_VERSION}-linux-x86_64-musl-static" \
    && ccache --version | grep -q "ccache version ${CCACHE_VERSION}"
