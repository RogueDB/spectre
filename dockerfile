FROM archlinux:latest

WORKDIR /home

RUN pacman -Syu --noconfirm \
    && pacman -S --noconfirm wget git go lsb-release onetbb jemalloc unzip bazel clang libblake3 mold \
    && pacman -Scc --noconfirm \
    && wget https://github.com/protocolbuffers/protobuf/releases/download/v35.1/protoc-35.1-linux-x86_64.zip \
    && unzip protoc-35.1-linux-x86_64.zip -d /home/temp \
    && ln -s /home/temp/bin/protoc /usr/local/bin/ \
    && rm protoc-35.1-linux-x86_64.zip \
    && pacman -Rns --noconfirm wget

WORKDIR /home/dev

