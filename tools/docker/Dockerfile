# Native aarch64 builder for Phim Tho Zero: Template deps + Raspberry Pi libcamera 0.8 (matches the CP0 image).
FROM debian:trixie-slim
COPY raspberrypi-archive-keyring.pgp /usr/share/keyrings/raspberrypi-archive-keyring.pgp
COPY raspi.sources /etc/apt/sources.list.d/raspi.sources
RUN apt-get update && apt-get install -y --no-install-recommends         build-essential cmake ninja-build git ca-certificates pkg-config         libpng-dev libjpeg-dev libfreetype-dev zlib1g-dev libfmt-dev libcjson-dev         libcamera-dev libv4l-dev file dpkg-dev     && rm -rf /var/lib/apt/lists/*
WORKDIR /src
