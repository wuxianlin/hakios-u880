# The build container of this port: everything the kernel, the loader, the user space and the images need, in one image --
# the dodge port's set (Ubuntu 24.04, clang-20 / lld-20 / llvm-20, the build packages, lzfse and 7zz for the IPSWs) and what
# the tablet needs beside: dtc (device trees), QEMU (the kernel in a virtual machine, the loader under OVMF), the arm64
# cross compiler and qemu-user (the driver tests as arm64 code), OpenSSL's headers (the loader's pacstrip).
#
#   docker build -t hakios-build:hakios-u880 --build-arg UID=$(id -u) --build-arg GID=$(id -g) docker/
#   docker/run.sh                  # makes the container (this repository at /repo, theos at /theos)
#   docker/build.sh kernel         # builds the kernel inside it
#
# Beside the image the build needs theos (cctools' ld64, ldid, the iPhoneOS 16.5 SDK) on the host, at the path
# docker/run.sh mounts (BUILDING.md says how it is made).
FROM ubuntu:24.04

ARG UID=1000
ARG GID=1000

ENV DEBIAN_FRONTEND=noninteractive

# the toolchain: the base set, then clang-20 (kernels built with ubuntu's default clang-18 ran slow and wedged
# mid-session), the IPSW tools, and the tablet's extras.  meson by pip: Mesa 26.3.2 (tools/gpu/build.sh, Turnip) wants 1.5 or
# later, and Ubuntu's is 1.3
RUN apt-get update -q && apt-get install -y --no-install-recommends \
        build-essential git curl xz-utils make flex bison m4 perl bc \
        python3 python3-pip python3-venv autoconf automake libtool pkg-config \
        clang lld llvm nasm zip unzip uuid-dev libncurses-dev ninja-build meson gawk glslang-tools \
        ca-certificates gnupg libssl-dev zlib1g-dev liblz4-dev \
        device-tree-compiler qemu-system-arm qemu-system-x86 qemu-utils ovmf \
        gcc-aarch64-linux-gnu qemu-user \
    && rm -rf /var/lib/apt/lists/* \
    && curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key \
        | gpg --dearmor -o /usr/share/keyrings/llvm.gpg \
    && echo "deb [signed-by=/usr/share/keyrings/llvm.gpg] https://apt.llvm.org/noble/ llvm-toolchain-noble-20 main" \
        > /etc/apt/sources.list.d/llvm20.list \
    && apt-get update -q && apt-get install -y --no-install-recommends clang-20 lld-20 llvm-20 \
    && rm -rf /var/lib/apt/lists/* \
    && python3 -m pip install --break-system-packages lzfse 'meson==1.12.1' \
    && curl -fsSL https://github.com/ip7z/7zip/releases/download/26.05/7z2605-linux-x64.tar.xz \
        | tar -xJ -C /usr/local/bin 7zz \
    && ln -sf /usr/local/bin/7zz /usr/local/bin/7z \
    && curl -fsSL https://github.com/blacktop/ipsw/releases/download/v3.1.751/ipsw_3.1.751_linux_x86_64.tar.gz \
        | tar -xz -C /usr/local/bin ipsw

# Rust: the runtime of Metal on Vulkan is Rust's, cross-built for aarch64-apple-ios (tools/gpu/build.sh).  rustup's stable
# of one version, from the official image of it, with the target beside the host's; RUSTUP_HOME is root's here, so the
# build names the toolchain's cargo and rustc directly instead of rustup's proxies
ENV RUSTUP_HOME=/usr/local/rustup CARGO_HOME=/usr/local/cargo
COPY --from=rust:1.100.1 /usr/local/rustup /usr/local/rustup
COPY --from=rust:1.100.1 /usr/local/cargo /usr/local/cargo
RUN /usr/local/cargo/bin/rustup target add aarch64-apple-ios

# the builder: the same uid as the host's user, so what the container writes is ours
RUN (userdel -f ubuntu 2>/dev/null || true) \
    && (groupdel ubuntu 2>/dev/null || true) \
    && (getent group $GID >/dev/null || groupadd -g $GID builder) \
    && useradd -m -u $UID -g $GID -s /bin/bash builder

USER builder
WORKDIR /repo
CMD ["sleep", "infinity"]
