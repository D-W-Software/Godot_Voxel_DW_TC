#!/usr/bin/env bash
# Runs a scene test of `project/tests/` in Godot, saves its output to `<test name>.log` and fails when the test failed.
#
# Usage, from the root of the repository, with the path of Godot in the GODOT environment variable:
#   run_scene_test.sh [options] <test name> <time limit in seconds> <success line> [test arguments...]
#
# Options:
#   --no-errors                   Also fail on other errors ("ERROR:"), for tests that cause none on purpose.
#   --no-leaks                    Also fail if objects, resources, RIDs or tasks are left at exit.
#   --expect-script-error <text>  Allow script errors of which the line contains this text, for tests that cause them on
#                                 purpose. Can be repeated.
#   --physics-engine <name>       Use this engine instead of the one of the project. Writes `project/override.cfg`, which
#                                 affects every Godot that starts in the project, and removes it at the end.
#
# A script error only stops the function it happens in: the test can still print its success line and exit with 0, or
# wait forever for the function that stopped. So the test counts as failed when:
# - it is still running after the time limit (it is stopped then),
# - it exits with a non-zero code,
# - it does not print its success line,
# - it prints a script error that is not expected.
set -uo pipefail

usage() {
	echo "Usage: run_scene_test.sh [--no-errors] [--no-leaks] [--expect-script-error <text>]..." \
		"[--physics-engine <name>] <test name> <time limit in seconds> <success line> [test arguments...]" >&2
	exit 2
}

no_errors=0
no_leaks=0
physics_engine=
expected_errors=()
while [[ "${1:-}" == --* ]]; do
	case "$1" in
		--no-errors)
			no_errors=1
			shift
			;;
		--no-leaks)
			no_leaks=1
			shift
			;;
		--expect-script-error)
			# An empty text would allow every script error.
			[ -n "${2:-}" ] || usage
			expected_errors+=("$2")
			shift 2
			;;
		--physics-engine)
			[ -n "${2:-}" ] || usage
			physics_engine="$2"
			shift 2
			;;
		*) usage ;;
	esac
done
# A limit of 0 would mean no limit.
[[ $# -ge 3 && -n "$3" && "$2" =~ ^[1-9][0-9]*$ ]] || usage
name="$1"
time_limit="$2"
success_line="$3"
shift 3
: "${GODOT:?Set GODOT to the path of the Godot executable}"

log="$name.log"
failed=0

if [ -n "$physics_engine" ]; then
	settings=project/override.cfg
	if [ -e "$settings" ]; then
		echo "::error::$settings exists already."
		exit 1
	fi
	trap 'rm -f "$settings"' EXIT
	printf '[physics]\n3d/physics_engine="%s"\n' "$physics_engine" > "$settings"
fi

echo "Running scene test $name (time limit: $time_limit s)"
# If Godot does not stop when asked to, it is killed 10 seconds later.
timeout -k 10 "$time_limit" "$GODOT" --headless --path project -s "res://tests/$name.gd" -- "$@" 2>&1 | tee "$log"
status=${PIPESTATUS[0]}

# 124: stopped at the time limit. 137: killed, because it did not stop.
if [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; then
	echo "::error::Scene test $name was stopped: it was killed, or still running after $time_limit s (exit code $status)."
	failed=1
elif [ "$status" -ne 0 ]; then
	echo "::error::Scene test $name exited with code $status."
	failed=1
fi

if ! grep -qF -- "$success_line" "$log"; then
	echo "::error::Scene test $name did not print \"$success_line\"."
	failed=1
fi

script_errors=$(grep -F -- "SCRIPT ERROR" "$log")
for expected in ${expected_errors[@]+"${expected_errors[@]}"}; do
	script_errors=$(printf '%s\n' "$script_errors" | grep -vF -- "$expected")
done
if [ -n "$script_errors" ]; then
	echo "::error::Scene test $name printed script errors:"
	printf '%s\n' "$script_errors"
	failed=1
fi

if [ "$no_errors" -eq 1 ]; then
	errors=$(grep -E '^ERROR:' "$log")
	if [ -n "$errors" ]; then
		echo "::error::Scene test $name printed errors:"
		printf '%s\n' "$errors"
		failed=1
	fi
fi

if [ "$no_leaks" -eq 1 ]; then
	# Some of them are only warnings.
	leaks=$(grep -iE '^(ERROR|WARNING): .*(leaked|still in use|tasks remain)' "$log")
	if [ -n "$leaks" ]; then
		echo "::error::Scene test $name left something at exit:"
		printf '%s\n' "$leaks"
		failed=1
	fi
fi

if [ "$failed" -ne 0 ]; then
	echo "Scene test $name FAILED. Full output: $log"
	exit 1
fi
echo "Scene test $name passed."
