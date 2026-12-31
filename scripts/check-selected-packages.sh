#!/usr/bin/env bash
# "make defconfig" silently drops a package whose dependencies cannot be met.
# Fail if a package selected in the seed is missing from the final config.
set -euo pipefail
seed="$1"
config="${2:-.config}"
selected() { grep -oE '^CONFIG_PACKAGE_[A-Za-z0-9_.+-]+=[ym]$' "$1" | sort; }

lost=0
while IFS= read -r line; do
	name="${line%=*}"
	# =m may become =y when another package needs it, never the reverse
	if [[ "$line" == *=m ]] && grep -qxF "$name=y" "$config"; then
		continue
	fi
	echo "check-selected-packages: $line from $seed is not in $config" >&2
	lost=1
done < <(comm -23 <(selected "$seed") <(selected "$config"))
[[ "$lost" == 0 ]] || exit 1
echo "check-selected-packages: ok"
