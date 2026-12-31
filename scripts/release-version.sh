#!/usr/bin/env bash
# Print the version of the next release, vX.Y.Z: the name of the newest file
# in docs/releases.
set -euo pipefail

cd "$(dirname "$0")/.."
version=$(find docs/releases -name 'v*.md' -printf '%f\n' | sed 's/\.md$//' |
	grep -xE 'v[0-9]+\.[0-9]+\.[0-9]+' | sort -V | tail -n 1)
[[ -n "$version" ]] || { echo "No release notes named vX.Y.Z.md in docs/releases" >&2; exit 1; }
echo "$version"
