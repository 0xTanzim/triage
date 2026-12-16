#!/usr/bin/env bash
set -euo pipefail

command -v docker >/dev/null || { echo "SKIP: docker is not installed"; exit 0; }
docker info >/dev/null 2>&1 || { echo "SKIP: the docker daemon is not reachable"; exit 0; }

out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
chmod 777 "$out"

case "$(uname -m)" in
  x86_64|amd64) docker_platform="linux/amd64" ;;
  aarch64|arm64) docker_platform="linux/arm64" ;;
  *) echo "FAIL: unsupported host architecture $(uname -m)" >&2; exit 1 ;;
esac

docker run --rm --platform "$docker_platform" --security-opt label=disable \
  -v "$PWD":/src:ro -v "$out":/out:rw \
  alpine@sha256:2dea97a48e36f00d50cb2bb9dda99384da355affd1e2041e85dcf20321d9cc83 sh -c '
  set -e
  apk add --no-cache build-base cmake ninja linux-headers >/dev/null
  mkdir -p /tmp/src
  tar -C /src --exclude=./build --exclude=./.git -cf - . | tar -C /tmp/src -xf -
  cd /tmp/src
  cmake --preset musl-static > /tmp/cmake-config.log 2>&1 || { cat /tmp/cmake-config.log; exit 1; }
  cmake --build --preset musl-static > /tmp/cmake-build.log 2>&1 || { cat /tmp/cmake-build.log; exit 1; }
  echo -n "container tests: "
  ./build/musl/triage_tests | tail -1
  ./build/musl/triage --version
  cp build/musl/triage /out/triage
  cp build/musl/triage_tests /out/triage_tests
  chmod 755 /out/triage /out/triage_tests
'

file "$out/triage" | grep -Eq "statically linked|static-pie linked" || {
  echo "FAIL: the artifact is not statically linked"; file "$out/triage"; exit 1; }
echo "ok   file reports a statically linked executable"

ldd_output="$(ldd "$out/triage" 2>&1 || true)"
case "$ldd_output" in
  *"not a dynamic executable"*|*"Not a valid dynamic program"*|*"statically linked"*)
    echo "ok   ldd reports a static executable" ;;
  *)
    echo "FAIL: ldd did not report a static executable"; echo "$ldd_output"; exit 1 ;;
esac

"$out/triage" --version | grep -q "standard: C++26" || {
  echo "FAIL: the artifact does not report C++26"; exit 1; }
echo "ok   the static artifact reports C++26"

echo "all musl-static checks passed"
