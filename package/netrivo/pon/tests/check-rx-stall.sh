#!/bin/sh
# Exercise the actual watchdog function with host-side kernel/API stubs.
# Requires a C compiler; no kernel tree or hardware is needed.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
scratch=$(mktemp -d)
trap 'rm -f "$scratch/rx-stall-test"; rmdir "$scratch"' 0
trap 'exit 1' 1 2 15

source_file=${1:-"$root/airoha-xpon/src/airoha-xpon-xgpon.c"}
{
	sed -n '/^#define AIROHA_XPON_RX_STALL_/p; /^#define AIROHA_XPON_MBI_OVERRUN_MASK_MS/p' \
		"$root/airoha-xpon/src/airoha-xpon-private.h"
	cat "$root/tests/rx-stall-stubs.h"
	sed -n '/^bool airoha_xpon_xgpon_rx_stall(/,/^}/p' "$source_file"
	cat "$root/tests/rx-stall-test.c"
} | "${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -x c - -o "$scratch/rx-stall-test"
"$scratch/rx-stall-test"
