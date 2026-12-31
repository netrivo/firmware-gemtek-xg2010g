#!/usr/bin/env bash
# Reuse the compiled host tools and cross toolchain between CI builds.
#   key   print a hash of everything they are built from (needs .config)
#   mark  mark them as up to date, after compiling or restoring them
set -euo pipefail

cd "$(dirname "$0")/.."

case "${1:-}" in
key)
	{
		# Raise this number to drop all caches.
		echo 1
		uname -m
		sed -n 's/^\(ID\|VERSION_ID\)=/\1=/p' /etc/os-release
		gcc -dumpfullversion
		git rev-parse HEAD:tools HEAD:toolchain HEAD:include HEAD:rules.mk \
			HEAD:scripts/patch-kernel.sh HEAD:target/linux/generic
		# Options of packages and the build version do not change the tools.
		grep '^CONFIG_' .config |
			grep -vE '^CONFIG_(PACKAGE|BUSYBOX|DEFAULT|MODULE_DEFAULT|FEED|VERSION)_' |
			LC_ALL=C sort
	} | sha256sum | cut -c1-32
	;;
mark)
	# A checkout makes all sources look new. The key already covers their
	# content, so make the stamps newer than the sources.
	shopt -s nullglob
	tools=(staging_dir/host/stamp/.tools_compile_*)
	gcc=(staging_dir/toolchain-*/stamp/.gcc_final_installed)
	[[ ${#tools[@]} == 1 && ${#gcc[@]} == 1 ]] || {
		echo "Host tools or toolchain are incomplete" >&2
		exit 1
	}
	find staging_dir/host/stamp "$(dirname "${gcc[0]}")" -type f -exec touch {} +
	touch "$(dirname "${gcc[0]}")/.toolchain_compile"
	;;
*)
	echo "usage: $0 key|mark" >&2
	exit 2
	;;
esac
