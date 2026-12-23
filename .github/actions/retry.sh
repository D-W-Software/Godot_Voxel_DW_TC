#!/usr/bin/env bash
# Runs a command until it succeeds, up to RETRY_TRIES times (default 3) with RETRY_PAUSE seconds (default 15) in
# between. If every try fails, exits with the status of the last one. For downloads: a dropped connection should not
# fail a build. The command must cope with what a failed try left behind.
# Usage: bash retry.sh <command> [arguments...]
# Messages go to stderr, so the output of the command can be captured. On Windows, use it in steps with `shell: bash`.

if [ $# -eq 0 ]; then
	echo "Usage: bash retry.sh <command> [arguments...]" >&2
	exit 2
fi

tries="${RETRY_TRIES:-3}"
pause="${RETRY_PAUSE:-15}"

for ((try = 1; ; try++)); do
	"$@" && exit 0
	status=$?
	if ((try >= tries)); then
		echo "::error::Failed $try times, giving up (exit code $status): $*" >&2
		exit "$status"
	fi
	echo "::warning::Try $try of $tries failed (exit code $status), next try in $pause s: $*" >&2
	sleep "$pause"
done
