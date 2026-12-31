#!/usr/bin/env bash
# Unpack the LLVM toolchain ImmortalWrt publishes for eBPF packages (bridger),
# so the build does not have to compile LLVM. Run it before make defconfig.
# If it cannot be used, the build falls back to compiling LLVM.
set -euo pipefail

cd "$(dirname "$0")/.."
url=https://downloads.immortalwrt.org/snapshots/targets/airoha/an7581
version=22.1.3
sha256=ee536e3f682e12d39b639c54ceff633f0901d2e09f7ea62558497fdd46fcbfb3
file="llvm-bpf-$version.Linux-x86_64.tar.zst"

if ! grep -qx "PKG_VERSION:=$version" tools/llvm-bpf/Makefile; then
	echo "::warning::tools/llvm-bpf is no longer $version, update $0; LLVM will be compiled"
	exit 0
fi
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
if ! curl -fsSL --retry 3 --max-time 600 -o "$tmp/$file" "$url/$file" ||
	! echo "$sha256  $tmp/$file" | sha256sum -c --quiet; then
	echo "::warning::$file is not available or has changed; LLVM will be compiled"
	exit 0
fi
tar --zstd -xf "$tmp/$file"
test -f llvm-bpf/.llvm-version
echo "Using prebuilt LLVM $(cat llvm-bpf/.llvm-version)"
