#!/usr/bin/env bash
# Idempotent installer for the triage performance-engineering toolkit.
# Intended for Cloud Agent `baseInstall` (system layer) and local bootstrap.
#
# Pins:
#   CMake 3.31.6          — product requires >= 3.30
#   GCC 16.2.0            — from docker.io/library/gcc@sha256:05005d4d...
#   Binutils 2.44         — gas understands GCC 16 `.base64`
#   FlameGraph            — brendangregg/FlameGraph@41fee1f99f9276008b7cd112fca19dc3ea84ac32
#   speedscope 1.23.1     — optional interactive flamegraphs
#   Ubuntu 24.04 apt pkgs — perf/bpf/heap/stress/sanitizer companions
set -euo pipefail

export DEBIAN_FRONTEND=noninteractive

HOST_ARCH="$(uname -m)"
case "$HOST_ARCH" in
  x86_64|amd64)
    CMAKE_ARCH=x86_64
    CRANE_ARCH=x86_64
    GCC_PLATFORM=linux/amd64
    ;;
  aarch64|arm64)
    CMAKE_ARCH=aarch64
    CRANE_ARCH=arm64
    GCC_PLATFORM=linux/arm64
    ;;
  *)
    echo "unsupported architecture: $HOST_ARCH" >&2
    exit 1
    ;;
esac

WORK="$(mktemp -d /tmp/triage-perf-XXXXXX)"
chmod 700 "$WORK"
cleanup() { rm -rf "$WORK"; }
trap cleanup EXIT

sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  linux-tools-common linux-tools-generic \
  bpftrace bpfcc-tools python3-bpfcc \
  heaptrack valgrind \
  stress-ng hyperfine \
  sysstat dwarves elfutils \
  strace ltrace binutils \
  numactl smem jq graphviz \
  ninja-build mold lld \
  clang-20 clang-tidy-20 clang-format-20 \
  libclang-rt-20-dev \
  cppcheck \
  ca-certificates curl wget xz-utils unzip git \
  python3 \
  build-essential \
  gcc-13 g++-13

# ---- CMake 3.31.6 ----
CMAKE_VER=3.31.6
if ! /usr/local/bin/cmake --version 2>/dev/null | grep -q "cmake version ${CMAKE_VER}"; then
  curl -fsSL -o "$WORK/cmake.tgz" \
    "https://github.com/Kitware/CMake/releases/download/v${CMAKE_VER}/cmake-${CMAKE_VER}-linux-${CMAKE_ARCH}.tar.gz"
  sudo mkdir -p /opt/cmake
  sudo tar -xzf "$WORK/cmake.tgz" -C /opt/cmake --strip-components=1
  sudo ln -sfn /opt/cmake/bin/cmake /usr/local/bin/cmake
  sudo ln -sfn /opt/cmake/bin/ctest /usr/local/bin/ctest
  sudo ln -sfn /opt/cmake/bin/cpack /usr/local/bin/cpack
fi

# ---- Binutils 2.44 (GCC 16 emits .base64; Ubuntu 24.04 gas 2.42 rejects it) ----
# Build with system GCC 13 so the bootstrap does not need .base64 itself.
# Only `as` is put on PATH — keep Ubuntu ar/ld/ranlib for GCC LTO plugins.
BINUTILS_VER=2.44
if [ ! -x /opt/binutils/bin/as ] || ! /opt/binutils/bin/as --version | head -1 | grep -q " ${BINUTILS_VER}"; then
  curl -fsSL -o "$WORK/binutils.tar.xz" \
    "https://ftpmirror.gnu.org/binutils/binutils-${BINUTILS_VER}.tar.xz"
  tar -xf "$WORK/binutils.tar.xz" -C "$WORK"
  mkdir -p "$WORK/binutils-build"
  (
    cd "$WORK/binutils-build"
    "../binutils-${BINUTILS_VER}/configure" \
      --prefix=/opt/binutils \
      --disable-nls \
      --disable-gprofng \
      --disable-gdb \
      --disable-gprof \
      --disable-werror \
      CC=/usr/bin/gcc-13 \
      CXX=/usr/bin/g++-13 \
      AR=/usr/bin/ar \
      RANLIB=/usr/bin/ranlib \
      AS=/usr/bin/as \
      LD=/usr/bin/ld
    make -j"$(nproc)"
    sudo make install
  )
fi
sudo ln -sfn /opt/binutils/bin/as /usr/local/bin/as

# ---- perf userspace binary (host kernels rarely match Ubuntu linux-tools) ----
PERF_BIN="$(ls -1 /usr/lib/linux-tools-*/perf 2>/dev/null | sort -V | tail -1 || true)"
if [ -n "${PERF_BIN}" ]; then
  sudo ln -sfn "$PERF_BIN" /usr/local/bin/perf
fi

# ---- Clang 20 as clang/clang++ ----
sudo update-alternatives --install /usr/bin/clang++ clang++ /usr/bin/clang++-20 200 || true
sudo update-alternatives --install /usr/bin/clang clang /usr/bin/clang-20 200 || true

# ---- GCC 16.2.0 from pinned gcc image digest ----
GCC_DIGEST='sha256:05005d4d1cb504925eb8241930b9fb8c8ade4b09d031b14943781391d6086cde'
if [ ! -x /opt/gcc-16/bin/g++ ] || ! /opt/gcc-16/bin/g++ --version | head -1 | grep -q '16.2.0'; then
  if [ ! -x /usr/local/bin/crane ]; then
    curl -fsSL -o "$WORK/gcr.tgz" \
      "https://github.com/google/go-containerregistry/releases/download/v0.20.3/go-containerregistry_Linux_${CRANE_ARCH}.tar.gz"
    tar -xzf "$WORK/gcr.tgz" -C "$WORK" crane
    sudo mv "$WORK/crane" /usr/local/bin/crane
  fi
  GCC_STAGING="$(mktemp -d "$WORK/gcc16-XXXXXX")"
  chmod 700 "$GCC_STAGING"
  crane --platform "$GCC_PLATFORM" export "gcc@${GCC_DIGEST}" "$GCC_STAGING/gcc16.tar"
  sudo rm -rf /opt/gcc-16
  sudo mkdir -p /opt/gcc-16
  sudo tar -xf "$GCC_STAGING/gcc16.tar" -C /opt/gcc-16 --strip-components=2 \
    usr/local/bin usr/local/lib usr/local/lib64 usr/local/libexec usr/local/include usr/local/share
fi
for b in gcc g++ c++ cpp gcov gcc-ar gcc-nm gcc-ranlib; do
  if [ -x "/opt/gcc-16/bin/$b" ]; then
    sudo ln -sfn "/opt/gcc-16/bin/$b" "/usr/local/bin/${b}-16"
  fi
done
# Install gcc/g++/gcov as separate masters — g++-13 already owns the g++/gcov
# alternative groups, so bundling them as slaves of gcc aborts under set -e.
sudo update-alternatives --install /usr/bin/gcc gcc /opt/gcc-16/bin/gcc 160
sudo update-alternatives --install /usr/bin/g++ g++ /opt/gcc-16/bin/g++ 160
sudo update-alternatives --install /usr/bin/gcov gcov /opt/gcc-16/bin/gcov 160
sudo update-alternatives --set gcc /opt/gcc-16/bin/gcc
sudo update-alternatives --set g++ /opt/gcc-16/bin/g++
sudo update-alternatives --set gcov /opt/gcc-16/bin/gcov
printf '%s\n' /opt/gcc-16/lib64 /opt/gcc-16/lib | sudo tee /etc/ld.so.conf.d/gcc-16.conf >/dev/null
sudo ldconfig

# ---- FlameGraph (pinned commit) ----
FG_COMMIT=41fee1f99f9276008b7cd112fca19dc3ea84ac32
if [ ! -f /opt/FlameGraph/COMMIT ] || [ "$(cat /opt/FlameGraph/COMMIT)" != "$FG_COMMIT" ]; then
  git clone https://github.com/brendangregg/FlameGraph.git "$WORK/FlameGraph"
  git -C "$WORK/FlameGraph" checkout "$FG_COMMIT"
  sudo mkdir -p /opt/FlameGraph
  sudo cp "$WORK/FlameGraph/flamegraph.pl" \
         "$WORK/FlameGraph/stackcollapse-perf.pl" \
         "$WORK/FlameGraph/stackcollapse-bpftrace.pl" \
         "$WORK/FlameGraph/stackcollapse.pl" \
         /opt/FlameGraph/
  sudo chmod +x /opt/FlameGraph/*.pl
  printf '%s\n' "$FG_COMMIT" | sudo tee /opt/FlameGraph/COMMIT >/dev/null
  sudo ln -sfn /opt/FlameGraph/flamegraph.pl /usr/local/bin/flamegraph.pl
  sudo ln -sfn /opt/FlameGraph/stackcollapse-perf.pl /usr/local/bin/stackcollapse-perf.pl
  sudo ln -sfn /opt/FlameGraph/stackcollapse-bpftrace.pl /usr/local/bin/stackcollapse-bpftrace.pl
fi

# ---- speedscope (optional; requires node/npm on PATH) ----
if command -v npm >/dev/null 2>&1; then
  npm install -g speedscope@1.23.1
  if command -v speedscope >/dev/null 2>&1; then
    SPEEDSCOPE_BIN="$(command -v speedscope)"
    # Avoid ln -sfn /usr/local/bin/speedscope -> /usr/local/bin/speedscope.
    if [ "$SPEEDSCOPE_BIN" != /usr/local/bin/speedscope ]; then
      sudo ln -sfn "$SPEEDSCOPE_BIN" /usr/local/bin/speedscope
    fi
  fi
fi

# Prefer userspace PMU when allowed (non-fatal if sysctl is locked).
sudo sysctl -w kernel.perf_event_paranoid=1 >/dev/null 2>&1 || true

echo "perf toolkit install complete"
g++ --version | head -1
clang++ --version | head -1
cmake --version | head -1
perf version 2>&1 | head -1 || true
