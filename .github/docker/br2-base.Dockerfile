FROM ubuntu:24.04

LABEL org.opencontainers.image.source="https://github.com/musicOS-for-walkman/musicOS"
LABEL org.opencontainers.image.description="Prebuilt Buildroot toolchain and base rootfs tree for musicOS (NW-ZX300A / NW-WM1A)"

ENV DEBIAN_FRONTEND=noninteractive \
    FORCE_UNSAFE_CONFIGURE=1 \
    RUSTUP_HOME=/usr/local/rustup \
    CARGO_HOME=/usr/local/cargo \
    PATH=/usr/local/cargo/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin

RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential bc bison flex cpio unzip rsync file \
      libncurses-dev python3 wget curl git perl patch \
      gzip bzip2 xz-utils zstd tar sed make binutils g++ \
      autoconf automake libtool pkg-config ed ca-certificates gnupg \
    && curl -fsSL https://deb.nodesource.com/setup_22.x | bash - \
    && apt-get install -y --no-install-recommends nodejs \
    && npm install -g pnpm@10 \
    && curl -fsSL https://sh.rustup.rs | sh -s -- -y \
       --profile minimal \
       --default-toolchain stable \
       --target armv7-unknown-linux-gnueabihf \
    && rm -rf /var/lib/apt/lists/* /root/.npm \
    && git config --global --add safe.directory /workspace

# Prebuilt Buildroot source tree + pruned output tree (host/, target/, staging,
# .config, Makefile, buildroot-config/, and per-package .stamp_* / .files-list*).
# Packed as a tar archive inside the root build container so 0700 directories
# (such as var/lib/bluetooth) preserve exact modes across the Docker build context.
ADD musicos-br2.tar /opt/musicos-br2/

WORKDIR /workspace
