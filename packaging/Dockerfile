FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        g++-12 gcc-12 make ninja-build pkg-config git ca-certificates curl xz-utils file python3 \
        bison flex libxkbcommon-dev libxkbcommon-x11-dev libxcb-xkb-dev \
        libxcb1-dev libxcb-res0-dev libvulkan-dev libgl-dev libwayland-dev glslc \
    && rm -rf /var/lib/apt/lists/*
RUN curl -sL https://github.com/Kitware/CMake/releases/download/v3.31.6/cmake-3.31.6-linux-x86_64.tar.gz \
    | tar xz -C /opt && ln -s /opt/cmake-3.31.6-linux-x86_64/bin/* /usr/local/bin/
ENV CC=gcc-12 CXX=g++-12
RUN git clone -q --depth 1 --branch vulkan-sdk-1.4.363.0 https://github.com/KhronosGroup/Vulkan-Headers.git /tmp/vkh \
    && cp -r /tmp/vkh/include/vulkan /tmp/vkh/include/vk_video /usr/local/include/ && rm -rf /tmp/vkh
