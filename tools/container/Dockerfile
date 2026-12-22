# syntax=docker/dockerfile:1
#
# The image of a session container: one headless Caliper session on Linux with an
# NVIDIA GPU (docs/development/session-containers.md). Build it from the root of
# a checkout with initialized submodules:
#
#   docker build -f tools/container/Dockerfile -t caliper-session .
#
# Each base image is pinned by its digest. Each Ubuntu package is pinned by the
# archive snapshot below, which fixes the version of every package, and each
# Python package by its version. The Linux build of the repository runs on the
# NVIDIA DGX Spark (docs/development/setup-and-build.md, Linux Training Build),
# thus the image takes the versions of that machine.

# CUDA 13.0 on Ubuntu 24.04 for arm64: the CUDA toolkit and the release of DGX OS
# on the DGX Spark. The tag holds nvcc 13.0.88, the compiler of that machine.
ARG CUDA_DEVEL_IMAGE=nvidia/cuda:13.0.2-devel-ubuntu24.04@sha256:5dc1bca23d05bd37b011be68ec470c03b403a5da07ec3a86e41af9470e9d0cc6
# The same Ubuntu release without the CUDA toolkit: the session needs only the
# driver, which the NVIDIA Container Toolkit mounts, and PyTorch brings its own
# CUDA libraries.
ARG UBUNTU_IMAGE=ubuntu:24.04@sha256:541f4bc68ba6724c7bbf055e3f8e9fd1be134f690a5521a22e7904249ed82f09
# uv's own image, the install method that uv documents for Docker. 0.13.15 is the
# uv of the DGX Spark, which built and installed the measured wheels.
ARG UV_IMAGE=ghcr.io/astral-sh/uv:0.13.15@sha256:9e1afff0fa28872489c48436636abdb8b81f1a7cb4ad2052e73cb28b834f0027
# One state of the Ubuntu archive for every apt-get of the image (Ubuntu's
# snapshot service, snapshot.ubuntu.com): the day before the first image.
ARG UBUNTU_SNAPSHOT=20261221T000000Z

FROM ${UV_IMAGE} AS uv

FROM ${CUDA_DEVEL_IMAGE} AS build
ARG UBUNTU_SNAPSHOT
# The build packages of the Linux build guide without libsecret, because a
# session keeps no agent key (CALIPER_WITH_SECRET_SERVICE=OFF). The X11 and
# Wayland headers stay, because the app still builds its window path. Rust 1.91
# builds the runtime WGSL compiler (cmake/CaliperWgsl.cmake): Naga 30.0.2 needs
# Rust 1.87 or later, and 1.91 is the newest Ubuntu package at that version or
# later that the snapshot holds. ccache keeps object files between image builds
# in a BuildKit cache. The CUDA package source goes first, because the image
# installs nothing from it and it has no snapshot.
RUN rm -f /etc/apt/sources.list.d/cuda*.list \
 && apt-get update --snapshot "${UBUNTU_SNAPSHOT}" \
 && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build git pkg-config ca-certificates ccache \
      python3-dev zlib1g-dev libcurl4-openssl-dev libssl-dev libgl-dev \
      libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev \
      libwayland-dev wayland-protocols libxkbcommon-dev \
      rustc-1.91 cargo-1.91 \
 && rm -rf /var/lib/apt/lists/*
ENV PATH=/usr/lib/rust-1.91/bin:${PATH}
COPY --from=uv /uv /usr/local/bin/uv

WORKDIR /src
COPY . .
# The number of compile jobs. Empty: the number of processors that CMake and
# Ninja find. A shared machine passes the cores that it gives the build.
ARG JOBS=

# Caliper App with the Vulkan renderer and the CUDA adapter, as the DGX Spark
# builds it. The source cache keeps the pinned source archives between builds
# (cmake/Dependencies.cmake, CALIPER_SOURCE_CACHE_DIR). The app finds two things
# beside its executable: the process that holds a library instrument, and the
# fonts and icons in assets.
RUN --mount=type=cache,id=caliper-ccache,target=/root/.cache/ccache \
    --mount=type=cache,id=caliper-sources,target=/root/.cache/caliper-sources \
    --mount=type=cache,id=caliper-cargo,target=/root/.cargo/registry \
    export CALIPER_SOURCE_CACHE_DIR=/root/.cache/caliper-sources CCACHE_DIR=/root/.cache/ccache \
 && cmake --preset release-notorch -B /build/app -DUSE_CUDA=ON -DCALIPER_WITH_VULKAN=ON \
      -DCALIPER_WITH_SECRET_SERVICE=OFF \
      -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
 && cmake --build /build/app --target caliper ${JOBS:+--parallel ${JOBS}} \
 && mkdir -p /out/bin \
 && cp -r /build/app/caliper /build/app/caliper-instrument-host /build/app/assets /out/bin/

# Caliper Py, built from source as the Linux installer builds it
# (tools/install.sh --linux-producer), with the build backends that the DGX
# Spark used for the measured wheel.
RUN --mount=type=cache,id=caliper-ccache,target=/root/.cache/ccache \
    --mount=type=cache,id=caliper-sources,target=/root/.cache/caliper-sources \
    --mount=type=cache,id=caliper-cargo,target=/root/.cargo/registry \
    --mount=type=cache,id=caliper-uv,target=/root/.cache/uv \
    export CALIPER_SOURCE_CACHE_DIR=/root/.cache/caliper-sources CCACHE_DIR=/root/.cache/ccache \
      CMAKE_C_COMPILER_LAUNCHER=ccache CMAKE_CXX_COMPILER_LAUNCHER=ccache UV_PYTHON_DOWNLOADS=never \
      ${JOBS:+CMAKE_BUILD_PARALLEL_LEVEL=${JOBS}} \
 && printf 'scikit-build-core==1.2.0\nnanobind==3.1.0\n' > /tmp/build-constraints.txt \
 && uv build --wheel --python /usr/bin/python3.12 --build-constraints /tmp/build-constraints.txt \
      --config-setting=build-dir=/build/wheel --out-dir /out/wheel .

FROM ${UBUNTU_IMAGE} AS session
ARG UBUNTU_SNAPSHOT
# tini runs as process 1: it passes SIGTERM and SIGINT to the app and reaps
# orphan processes, the job that Docker documents for --init. The image carries
# it so that each start of the image has it. The Vulkan loader finds the NVIDIA
# driver that the NVIDIA Container Toolkit mounts. Python 3.12 runs the managed
# runs, the version of the measured PyTorch wheels.
RUN apt-get update --snapshot "${UBUNTU_SNAPSHOT}" \
 && apt-get install -y --no-install-recommends tini libvulkan1 python3.12 ca-certificates \
 && rm -rf /var/lib/apt/lists/*
COPY --from=uv /uv /usr/local/bin/uv

# The Python environment of the managed runs: the PyTorch and TorchVision builds
# for CUDA 13.2 that the Linux installer installs, and Caliper Py with its
# dependencies at the versions of the DGX Spark.
RUN --mount=type=bind,from=build,source=/out/wheel,target=/wheel \
    --mount=type=cache,id=caliper-uv,target=/root/.cache/uv \
    export UV_PYTHON_DOWNLOADS=never UV_LINK_MODE=copy \
 && uv venv --python /usr/bin/python3.12 /opt/caliper/venv \
 && uv pip install --python /opt/caliper/venv/bin/python --compile-bytecode \
      --index-url https://download.pytorch.org/whl/cu132 \
      'torch==2.15.0+cu132' 'torchvision==0.29.1+cu132' \
 && uv pip install --python /opt/caliper/venv/bin/python --compile-bytecode \
      'numpy==2.5.5' 'websockets==17.4' 'pillow==13.0.0' /wheel/caliper-*.whl

COPY --from=build /out/bin/ /opt/caliper/bin/
COPY tools/container/session-entry.sh /opt/caliper/bin/session-entry.sh

# compute and utility give CUDA and nvidia-smi. graphics gives the Vulkan driver
# and its ICD file, which the renderer needs (NVIDIA Container Toolkit,
# driver capabilities). The session keeps all its state in /data, the data
# folder that the person mounts. HOME is /tmp, because the container runs with
# the person's user id, which has no home in the image, and the caches of
# Python and PyTorch end with the container.
ENV NVIDIA_DRIVER_CAPABILITIES=compute,utility,graphics \
    CALIPER_DATA_DIR=/data \
    CALIPER_RUN_PYTHON=/opt/caliper/venv/bin/python \
    HOME=/tmp
ENTRYPOINT ["/usr/bin/tini", "--", "/opt/caliper/bin/session-entry.sh"]
