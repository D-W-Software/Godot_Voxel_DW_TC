#!/usr/bin/env bash
# Runs a Godot command that executes the voxel tests, saves its output to a log and fails when the tests failed.
#
# Usage: run_voxel_tests.sh <log file> <command> [args...]
#
# How the tests report failure: they do not set an exit code. A failed ZN_TEST_ASSERT prints
# "ERROR: FATAL: Condition ... is false." and then traps (crashes the process), so the run never reaches the end
# marker. Other problems are printed as Godot errors. The run counts as failed when:
# - the command exits with a non-zero code (e.g. the crash of a failed assertion),
# - the "Voxel tests begin" or "Voxel tests end" marker is missing (tests not compiled in, extension not loaded,
#   or the run stopped in the middle),
# - any line between the two markers is a Godot error ("ERROR:", "SCRIPT ERROR:") or a "FATAL:" assertion.
set -uo pipefail

log="$1"
shift

echo "Running: $*"
"$@" 2>&1 | tee "$log"
status=${PIPESTATUS[0]}

begin='------------ Voxel tests begin -------------'
end='------------ Voxel tests end -------------'
failed=0

if [ "$status" -ne 0 ]; then
	echo "::error::The test run exited with code $status."
	failed=1
fi
if ! grep -qF -- "$begin" "$log"; then
	echo "::error::The voxel tests did not start (no \"Voxel tests begin\" line)."
	failed=1
elif ! grep -qF -- "$end" "$log"; then
	echo "::error::The voxel tests did not finish (no \"Voxel tests end\" line)."
	failed=1
fi

# Errors printed while the tests ran (from the begin marker to the end marker, or to the end of the log).
errors=$(awk -v b="$begin" -v e="$end" '
	index($0, b) { inside = 1; next }
	index($0, e) { inside = 0 }
	inside && (/^(SCRIPT )?ERROR:/ || /FATAL:/) { print }
' "$log")
if [ -n "$errors" ]; then
	echo "::error::The voxel tests printed errors:"
	printf '%s\n' "$errors"
	failed=1
fi

if [ "$failed" -ne 0 ]; then
	echo "Voxel tests FAILED. Full output: $log"
	exit 1
fi
echo "Voxel tests passed."
