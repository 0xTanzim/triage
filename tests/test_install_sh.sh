#!/usr/bin/env bash
# End-to-end local check for install.sh across architectures and failure paths.
set -euo pipefail

cd "$(dirname "$0")/.."
BIN="${1:-build/release/triage}"
[ -x "$BIN" ] || { echo "missing binary: $BIN" >&2; exit 1; }

sh -n install.sh

tmp=$(mktemp -d)
server_pid=""
cleanup() {
  [ -n "$server_pid" ] && kill "$server_pid" 2>/dev/null || true
  rm -rf "$tmp"
}
trap cleanup EXIT

mkdir -p "$tmp/srv/pkg" "$tmp/dest"
cp "$BIN" "$tmp/srv/pkg/triage"
tar -C "$tmp/srv/pkg" -czf "$tmp/srv/triage-linux-x86_64-musl.tar.gz" triage
cp "$tmp/srv/triage-linux-x86_64-musl.tar.gz" "$tmp/srv/triage-linux-x86_64-gnu.tar.gz"
cp "$tmp/srv/triage-linux-x86_64-musl.tar.gz" "$tmp/srv/triage-linux-aarch64-musl.tar.gz"
(cd "$tmp/srv" && sha256sum triage-linux-*.tar.gz > SHA256SUMS)

port=$(python3 -c '
import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
')

python3 -m http.server "$port" --bind 127.0.0.1 --directory "$tmp/srv" >/dev/null 2>&1 &
server_pid=$!
sleep 0.4

# 1. Architecture normalization (--arch arm64 -> aarch64, --arch amd64 -> x86_64).
sh install.sh --arch arm64 --musl --dry-run | grep -q "Linux aarch64"
sh install.sh --arch amd64 --musl --dry-run | grep -q "Linux x86_64"
echo "ok   install.sh normalizes x86_64 and aarch64"

# 2. Happy install over loopback HTTP + checksum verification.
TRIAGE_DOWNLOAD_URL="http://127.0.0.1:$port" \
  sh install.sh --musl --dir "$tmp/dest" --version v1.0.0 >/dev/null
"$tmp/dest/triage" --version | grep -q "standard: C++26"
echo "ok   install.sh installs and verifies SHA256SUMS"

# 3. Auto fallback: if gnu binary cannot execute, fall back cleanly to musl.
mkdir -p "$tmp/srv/badgnu"
printf '#!/bin/sh\nexit 1\n' > "$tmp/srv/badgnu/triage"
chmod 755 "$tmp/srv/badgnu/triage"
tar -C "$tmp/srv/badgnu" -czf "$tmp/srv/triage-linux-x86_64-gnu.tar.gz" triage
(cd "$tmp/srv" && sha256sum triage-linux-*.tar.gz > SHA256SUMS)
rm -f "$tmp/dest/triage"
TRIAGE_DOWNLOAD_URL="http://127.0.0.1:$port" \
  sh install.sh --dir "$tmp/dest" --version v1.0.0 >/dev/null
"$tmp/dest/triage" --version | grep -q "standard: C++26"
echo "ok   install.sh auto-falls back to static musl"

# 4. Tampered archive must fail checksum check and not overwrite.
printf 'corrupt' >> "$tmp/srv/triage-linux-x86_64-musl.tar.gz"
if TRIAGE_DOWNLOAD_URL="http://127.0.0.1:$port" \
     sh install.sh --musl --dir "$tmp/dest" --version v1.0.0 >/dev/null 2>&1; then
  echo "FAIL: install.sh accepted tampered tarball" >&2
  exit 1
fi
echo "ok   install.sh rejects SHA256 mismatch"

# 5. Non-localhost plain HTTP must be rejected.
if TRIAGE_DOWNLOAD_URL="http://example.com/releases" \
     sh install.sh --musl --dir "$tmp/dest" --dry-run >/dev/null 2>&1; then
  echo "FAIL: install.sh accepted remote plain HTTP" >&2
  exit 1
fi
echo "ok   install.sh enforces HTTPS outside loopback"
