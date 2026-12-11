FROM archlinux:latest

WORKDIR /home

RUN pacman -Syu --noconfirm \
    && pacman -S --noconfirm \
        wget git go lsb-release onetbb jemalloc unzip bazel cmake ninja clang lld libblake3 mold cuda \
        mingw-w64-gcc mingw-w64-binutils mingw-w64-crt mingw-w64-headers mingw-w64-winpthreads \
    && pacman -Scc --noconfirm \
    && wget https://github.com/protocolbuffers/protobuf/releases/download/v35.1/protoc-35.1-linux-x86_64.zip \
    && unzip protoc-35.1-linux-x86_64.zip -d /home/temp \
    && ln -s /home/temp/bin/protoc /usr/local/bin/ \
    && rm protoc-35.1-linux-x86_64.zip \
    && pacman -Rns --noconfirm wget

ENV CUDA_PATH=/opt/cuda
ENV CUDACXX=/opt/cuda/bin/nvcc
ENV PATH="/opt/cuda/bin:${PATH}"

WORKDIR /home/dev
