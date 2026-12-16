FROM ubuntu:22.04

ARG DEBIAN_FRONTEND=noninteractive
ARG http_proxy
ARG https_proxy

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ninja-build pkg-config git ca-certificates \
        autoconf autoconf-archive automake libtool autotools-dev dh-exec \
        libboost-dev libboost-serialization-dev libhiredis-dev libzmq3-dev nlohmann-json3-dev uuid-dev \
        libnl-3-dev libnl-genl-3-dev libnl-route-3-dev libnl-nf-3-dev \
        libgtest-dev libgmock-dev googletest \
        doxygen graphviz aspell aspell-en perl libxml-simple-perl libpcap-dev \
        python3 python3-dev python3-distutils redis-server redis-tools gdb \
    && rm -rf /var/lib/apt/lists/*

# Pinned to the same date as the reference sonic-swss checkout (e1aa62a, 2026-11-25).
ARG SWSS_COMMON_SHA=46f427bf153677fc3536fd46d00cf1cf80f67f42
ARG SAIREDIS_SHA=9ed162a39bedd4b643bfac9eb43a0039d62af09c

COPY build-deps.sh /tmp/build-deps.sh
RUN SWSS_COMMON_SHA=${SWSS_COMMON_SHA} SAIREDIS_SHA=${SAIREDIS_SHA} bash /tmp/build-deps.sh \
    && rm -rf /src

ENV http_proxy= https_proxy=
WORKDIR /work
