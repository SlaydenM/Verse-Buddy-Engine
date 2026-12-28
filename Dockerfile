# Match the CUDA version to your host driver (check with `nvidia-smi`)
FROM nvidia/cuda:13.2.1-cudnn-devel-ubuntu24.04

ENV DEBIAN_FRONTEND=noninteractive

WORKDIR /app

# Install GCC 15, CMake, Ninja, and common C++ build dependencies
RUN apt-get update && apt-get install -y \
    build-essential \
    cmake \
    ninja-build \
    git \
    pkg-config \
    curl \
    libssl-dev \
    entr \
    bzip2 \
    libboost-dev \
    gdb \
    libcurl4-openssl-dev \
    nlohmann-json3-dev \
    && apt-get clean \
    && rm -rf /var/lib/apt/lists/*

# Download pre-built sherpa-onnx v2.0.4 C/C++ shared libs + headers
RUN mkdir -p /opt/sherpa-onnx && \
    curl -L https://github.com/k2-fsa/sherpa-onnx/releases/download/v2.0.4/sherpa-onnx-v2.0.4-linux-x64-shared.tar.bz2 \
    | tar -xjf - -C /opt/sherpa-onnx --strip-components=1 && \
    echo "/opt/sherpa-onnx/lib" > /etc/ld.so.conf.d/sherpa-onnx.conf && \
    ldconfig

# Copy source and perform an out-of-source build into /build
COPY . /app
RUN cmake -S /app -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    && cmake --build /build -j$(nproc)

EXPOSE 8080

# Replace "server" with your CMake executable target name
CMD ["/build/health_check"]