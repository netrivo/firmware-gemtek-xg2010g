#!/usr/bin/env bash
# Print the release notes for a firmware image: docs/releases/template.md
# filled with the notes of its version.
set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 ]]; then
	echo "Usage: $0 <image.itb> [vX.Y.Z]" >&2
	exit 2
fi

image=$(realpath "$1")
cd "$(dirname "$0")/.."
notes=docs/releases/${2:-$(bash scripts/release-version.sh)}.md
[[ -s "$notes" ]] || { echo "$notes is missing" >&2; exit 1; }

sha256=$(sha256sum "$image" | cut -d' ' -f1)
epoch=$(<package/netrivo/ota/root/etc/netrivo-ota-config-epoch)

while IFS= read -r line; do
	if [[ "$line" == @NOTES@ ]]; then
		cat "$notes"
		continue
	fi
	line=${line//@SHA256@/$sha256}
	printf '%s\n' "${line//@EPOCH@/$epoch}"
done < docs/releases/template.md
