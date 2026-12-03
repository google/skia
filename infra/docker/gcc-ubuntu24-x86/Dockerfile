# This was ubuntu:24.04 on Dec 1 2026.
FROM ubuntu@sha256:562111b88caa79c71391c0c4d3c2114a7d5c35915c20561fd893cb1e07929e6b

ARG DEBIAN_FRONTEND=noninteractive

RUN dpkg --add-architecture i386 && \
  apt-get update && apt-get upgrade -y && apt-get install -y \
  build-essential \
  gcc-14 \
  g++-14 \
  gcc-14-multilib \
  g++-14-multilib \
  ca-certificates \
  libfontconfig-dev:i386 \
  libglu-dev:i386 \
  python3 \
  && rm -rf /var/lib/apt/lists/*

RUN update-alternatives --install /usr/bin/gcc gcc /usr/bin/gcc-14 100 \
  --slave /usr/bin/g++ g++ /usr/bin/g++-14 \
  --slave /usr/bin/gcov gcov /usr/bin/gcov-14 \
  --slave /usr/bin/gcc-ar gcc-ar /usr/bin/gcc-ar-14 \
  --slave /usr/bin/gcc-nm gcc-nm /usr/bin/gcc-nm-14 \
  --slave /usr/bin/gcc-ranlib gcc-ranlib /usr/bin/gcc-ranlib-14 \
  && ln -sf /usr/bin/cpp-14 /usr/bin/cpp

RUN ln -s /usr/bin/python3 /usr/bin/python
