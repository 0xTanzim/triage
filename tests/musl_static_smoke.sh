#!/usr/bin/env bash
# musl static verification (task 9.1).
#
# Builds and tests the musl-static preset inside an Alpine container, then
# verifies the artifact on the host: statically linked, no dynamic loader, and
# a valid JSON document from `info --json`. The container is only a build
# environment; the product has no dependency on it.
#
# Skips with exit 0 when Docker is unavailable.
set -euo pipefail

command -v docker >/dev/null || { echo "SKIP: docker is not installed"; exit 0; }
docker info >/dev/null 2>&1 || { echo "SKIP: the docker daemon is not reachable"; exit 0; }

out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
chmod 777 "$out"

docker run --rm --platform linux/amd64 --security-opt label=disable \
  -v "$PWD":/src:ro -v "$out":/out:rw \
  -e "VITALS_UID=$(id -u)" alpine:3.22 sh -c '
  set -e
  apk add --no-cache build-base cmake ninja linux-headers >/dev/null
  mkdir -p /tmp/src
  tar -C /src --exclude=./build --exclude=./.git -cf - . | tar -C /tmp/src -xf -
  cd /tmp/src
  cmake --preset musl-static >/dev/null
  cmake --build --preset musl-static >/dev/null
  echo -n "container tests: "
  ./build/musl/vitals_tests | tail -1
  ./build/musl/vitals info --json > /out/info.json
  cp build/musl/vitals /out/vitals
  cp build/musl/vitals_tests /out/vitals_tests
  chmod 755 /out/vitals /out/vitals_tests
  chmod 644 /out/info.json
'

file "$out/vitals" | grep -q "statically linked" || {
  echo "FAIL: the artifact is not statically linked"; file "$out/vitals"; exit 1; }
echo "ok   file reports a statically linked executable"

# ldd exits non-zero for a static binary, so inspect its output, not its status.
ldd_output="$(ldd "$out/vitals" 2>&1 || true)"
case "$ldd_output" in
  *"not a dynamic executable"*|*"Not a valid dynamic program"*)
    echo "ok   ldd reports a static executable" ;;
  *)
    echo "FAIL: ldd did not report a static executable"; echo "$ldd_output"; exit 1 ;;
esac

python3 - "$out/info.json" <<'PY'
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc["schema_version"] == 1
assert doc["system"]["available"] is True
print("ok   info --json produced a valid document on the host")
PY

echo "all musl-static checks passed"
