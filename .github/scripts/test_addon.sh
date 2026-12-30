#!/usr/bin/env bash
# Tests the finished addon in an empty project: once with the debug library, once with the release library.
#
# Usage: test_addon.sh <GodotVoxelExtension.zip> <entry of the platform in voxel.gdextension, like linux.x86_64>
# GODOT is the path of the Godot editor. The project is made in a new temporary folder.
set -uo pipefail

if [ $# -ne 2 ] || [ ! -f "$1" ]; then
	echo "Usage: test_addon.sh <GodotVoxelExtension.zip> <platform>.<architecture>" >&2
	exit 2
fi
: "${GODOT:?Set GODOT to the path of the Godot executable}"
archive="$1"
platform="${2%%.*}"
arch="${2#*.}"
scripts="$(cd "$(dirname "$0")" && pwd)"
project="$(mktemp -d)"
failed=0

bash "$scripts/unpack_zip.sh" "$archive" "$project" || exit 1
cp "$scripts/addon_check/addon_check.gd" "$project/" || exit 1
printf 'config_version=5\n\n[application]\n\nconfig/name="Addon check"\n' > "$project/project.godot"
extension="$project/addons/zylann.voxel/voxel.gdextension"
commit="$(sed -n 's/^Commit: //p' "$project/addons/zylann.voxel/VERSION.txt" | tr -d '\r')"
release="$(sed -nE "s/^$platform\.release\.$arch *= *\"([^\"]*)\".*/\1/p" "$extension")"
if [ -z "$commit" ] || [ -z "$release" ]; then
	echo "::error::The addon has no commit in VERSION.txt, or no entry $platform.release.$arch."
	exit 1
fi

# Registers the extension. The exit code is ignored for the reason explained in extension_builds.yml.
timeout -k 10 600 "$GODOT" --headless --path "$project" --import || echo "::warning::Project import exited with $?"

# <name>
check() {
	local log="addon_check_$1.log"
	echo "--- $1 library"
	timeout -k 10 120 "$GODOT" --headless --path "$project" -s res://addon_check.gd -- "$commit" 2>&1 | tee "$log"
	local status=${PIPESTATUS[0]}
	if [ "$status" -ne 0 ] || ! grep -qF "Addon check passed" "$log" || grep -E '^(SCRIPT |USER )?ERROR:' "$log"; then
		echo "::error::The $1 library of the addon failed (exit code $status)."
		failed=1
	fi
	rm -f "$project"/save.sqlite*
}

check debug
# The editor only loads the debug entry, so it gets the release library
sed -i -E "s|^($platform\.debug\.$arch *= *).*|\1\"$release\"|" "$extension"
grep "^$platform\.debug\.$arch" "$extension"
check release

rm -rf "$project"
exit "$failed"
