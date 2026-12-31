#!/usr/bin/env bash
# Copy the seed config of this device to .config.
set -euo pipefail
seed="${1:-configs/xg2010g.config}"
output="${2:-.config}"
cp -- "$seed" "$output"
