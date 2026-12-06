# Linux build environment for the CS:GO legacy vuln-patch plugin: 32-bit (CS:GO servers are x86)
# on Ubuntu 18.04, so the plugin needs no newer glibc than 2.27 and loads on older server
# distributions too. libstdc++/libgcc are linked statically. GCC 8 (not the release default 7)
# for complete C++17 support; gcc-multilib provides the 32-bit asm/ headers.
#   docker build -t legacyfix-csgo-build:bionic -f patcher/server/docker/Dockerfile patcher/server
#   see the build-patcher workflow for the build itself
FROM ubuntu:18.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
 && apt-get install -y --no-install-recommends gcc-multilib g++-multilib gcc-8-multilib g++-8-multilib \
    python3 python3-pip python3-setuptools git ca-certificates \
 && rm -rf /var/lib/apt/lists/*
ENV CC=gcc-8 CXX=g++-8
COPY deps/ambuild /tmp/ambuild
RUN pip3 install --no-cache-dir /tmp/ambuild && rm -rf /tmp/ambuild
WORKDIR /src
