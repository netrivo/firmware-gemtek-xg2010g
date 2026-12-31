#!/usr/bin/env bash
# Run a command, save its output to a log and report progress every minute.
# Usage: run-with-progress.sh <log> <command> [args...]
set -uo pipefail

log="$1"
shift
interval="${PROGRESS_INTERVAL:-60}"
start=$SECONDS
: > "$log"

(
	while sleep "$interval"; do
		printf '[progress] %d min, %d log lines, %s free, last: %s\n' \
			"$(((SECONDS - start) / 60))" "$(wc -l < "$log")" \
			"$(df -h --output=avail . | tail -1 | tr -d ' ')" \
			"$(tail -n 1 "$log" | cut -c1-120)"
	done
) &
reporter=$!
trap 'kill "$reporter" 2>/dev/null' EXIT

"$@" 2>&1 | tee -a "$log"
exit "${PIPESTATUS[0]}"
