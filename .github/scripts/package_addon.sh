#!/usr/bin/env bash
# Makes the addon from the libraries of one build, and checks it. Fork addition, see "CI and artifacts" in FORK.md.
#
# Usage: package_addon.sh <folder with the libraries> <output folder>
#
# Environment variables:
#   VERSION      Name of the version, for example a tag. Default: "development build".
#   COMMIT       Full hash of the commit the libraries must come from. Default: the commit that is checked out.
#   GODOT_CPP    Folder of godot-cpp. Default: thirdparty/godot-cpp.
#   SOURCE_ROOT  Root of the repository. Default: the repository of this script.
#
# Creates in the output folder:
#   addons/zylann.voxel/            What belongs in a project, and nothing else.
#   GodotVoxelExtension.zip         The same, to be unpacked in the root of a project.
#   GodotVoxelExtension.zip.sha256
#
# All checks run, each failed one prints an error, and the script fails if there is any. The archive is only made if
# all passed. Needs readelf and zip.
set -uo pipefail

if [ $# -ne 2 ]; then
	echo "Usage: package_addon.sh <folder with the libraries> <output folder>" >&2
	exit 2
fi
root="${SOURCE_ROOT:-$(cd "$(dirname "$0")/../.." && pwd)}"
bin="$1"
out="$2"
version="${VERSION:-development build}"
commit="${COMMIT:-$(git -C "$root" rev-parse HEAD)}"
godot_cpp="${GODOT_CPP:-$root/thirdparty/godot-cpp}"
source_addon="$root/project/addons/zylann.voxel"
addon="$out/addons/zylann.voxel"
extension="$addon/voxel.gdextension"

errors=0
fail() {
	echo "::error::$*"
	errors=$((errors + 1))
}
die() {
	echo "::error::$*"
	exit 1
}

command -v readelf > /dev/null || die "readelf is missing."
command -v zip > /dev/null || die "zip is missing."
[[ "$commit" =~ ^[0-9a-f]{40}$ ]] || die "\"$commit\" is not the full hash of a commit."
[ -d "$bin" ] || die "The folder of the libraries, $bin, does not exist."
[ ! -e "$addon" ] || die "$addon exists already."

# --- Files ------------------------------------------------------------------------------------------------------------
# This lists what to take. Whatever else is in the repository or in `project/` stays out.

mkdir -p "$addon/bin" "$addon/editor/icons" || exit 1
cp "$bin"/* "$addon/bin/" || die "There are no libraries in $bin."
cp "$source_addon"/editor/icons/*.svg "$addon/editor/icons/" || exit 1
tr -d '\r' < "$source_addon/voxel.gdextension-release" > "$extension" || exit 1
cp "$source_addon/voxel.gdextension.uid" "$root/LICENSE.md" "$addon/" || exit 1

# --- Oldest version of Godot ------------------------------------------------------------------------------------------
# godot-cpp refuses to load in a Godot older than the API it was generated from.

api="$godot_cpp/gdextension/extension_api.json"
api_number() {
	grep -m 1 -oE "\"version_$1\": *[0-9]+" "$api" | grep -oE '[0-9]+$'
}
oldest_godot="$(api_number major).$(api_number minor)"
[[ "$oldest_godot" =~ ^[0-9]+\.[0-9]+$ ]] || die "Can't read the version of Godot from $api."
api_patch="$(api_number patch)"
[ "${api_patch:-0}" = 0 ] || oldest_godot="$oldest_godot.$api_patch"

minimum="$(sed -nE 's/^compatibility_minimum *= *"([^"]*)".*/\1/p' "$extension")"
[ "$minimum" = "$oldest_godot" ] ||
	fail "voxel.gdextension-release has compatibility_minimum \"$minimum\", but godot-cpp needs Godot $oldest_godot."

# --- Entries of voxel.gdextension -------------------------------------------------------------------------------------

for entry in \
	windows.debug.x86_64 windows.release.x86_64 \
	linux.debug.x86_64 linux.release.x86_64 linux.debug.arm64 linux.release.arm64 \
	android.debug.x86_64 android.release.x86_64 android.debug.arm64 android.release.arm64; do
	grep -qE "^${entry//./\\.} *= *\"" "$extension" || fail "voxel.gdextension has no entry $entry."
done

while IFS= read -r path; do
	[ -f "$addon/$path" ] || fail "voxel.gdextension names $path, which is missing."
done < <(sed -nE 's/^[^;=]+= *"\.\/([^"]*)".*/\1/p' "$extension")
if grep -E '^[^;=]+= *"res://' "$extension"; then
	fail "voxel.gdextension has absolute paths."
fi

# --- Libraries --------------------------------------------------------------------------------------------------------

# The name of a unit test, which is only in libraries that contain the tests
test_name=test_box3i_intersects
grep -q "VOXEL_TEST($test_name)" "$root/tests/tests.cpp" ||
	die "$test_name is not in tests/tests.cpp anymore: use another test to find libraries with tests."

for library in "$addon"/bin/*; do
	name="$(basename "$library")"
	grep -qF "\"./bin/$name\"" "$extension" || fail "voxel.gdextension does not name bin/$name."
	# `voxel_version.py` writes it into all libraries
	grep -aqF "$commit" "$library" || fail "bin/$name was not built from commit $commit."
	if grep -aqF "$test_name" "$library"; then
		fail "bin/$name contains the unit tests."
	fi
	case "$name" in
		*.android.*)
			# Android devices with memory pages of 16 KB only load libraries that are aligned to them
			alignments="$(readelf -lW "$library" 2> /dev/null | awk '$1 == "LOAD" { print $NF }')"
			[ -n "$alignments" ] || fail "bin/$name: can't read its segments."
			for alignment in $alignments; do
				if ((alignment < 0x4000)); then
					fail "bin/$name has a segment aligned to $alignment. It must be at least 0x4000 (16 KB)."
					break
				fi
			done
			;;
	esac
done

# --- Licenses ---------------------------------------------------------------------------------------------------------

licenses="$addon/THIRD_PARTY_LICENSES.txt"

title() {
	printf '\n%s\n%s\n%s\n\n' "$(printf '=%.0s' {1..80})" "$1" "$(printf '=%.0s' {1..80})" >> "$licenses"
}
# <name> <file>
add_license_file() {
	title "$1"
	if [ -s "$2" ]; then
		tr -d '\r' < "$2" >> "$licenses"
	else
		fail "The license of $1 is missing: $2"
	fi
}
# <name> <file> <text that must be in it>: takes the comment at the start of a source file
add_license_comment() {
	title "$1"
	local text
	text="$(tr -d '\r' < "$2" 2> /dev/null | awk '
		/^\/\// { sub(/^\/\/ ?/, ""); print; next }
		/^\/\*.*\*\/$/ { sub(/^\/\* ?/, ""); sub(/ *\*\/$/, ""); print; next }
		{ exit }')"
	if grep -qF -- "$3" <<< "$text"; then
		# FastNoiseLite has a drawing in the same comment
		sed '/cldxkO00KKXX/,$d' <<< "$text" >> "$licenses"
	else
		fail "The license of $1 is missing: $2"
	fi
}

cat > "$licenses" << 'EOF'
This addon contains code of the projects below, with these licenses. The license of the addon itself is in LICENSE.md.
EOF

# A new library must be listed here, or marked as not included
for folder in "$root"/thirdparty/*/; do
	case "$(basename "$folder")" in
		fast_noise)
			add_license_comment "FastNoiseLite" "$folder/FastNoiseLite.h" "Permission is hereby granted"
			;;
		lz4) add_license_file "LZ4" "$folder/LICENSE" ;;
		meshoptimizer) add_license_file "meshoptimizer" "$folder/LICENSE.md" ;;
		sqlite)
			title "SQLite"
			cat >> "$licenses" << 'EOF'
SQLite is in the public domain. See https://sqlite.org/copyright.html
EOF
			;;
		# Only in builds as a module of Godot
		fast_noise_2) ;;
		# Below
		godot-cpp) ;;
		*) fail "thirdparty/$(basename "$folder") has no entry in package_addon.sh. Add its license, or mark it as not included." ;;
	esac
done

add_license_file "godot-cpp" "$godot_cpp/LICENSE.md"
add_license_comment "Godot Engine (parts of the code)" "$root/util/godot/core/random_pcg.cpp" "Permission is hereby granted"
add_license_comment "Transvoxel tables" "$root/meshers/transvoxel/transvoxel_tables.cpp" "Eric Lengyel"

title "PCG"
cat >> "$licenses" << 'EOF'
*Really* minimal PCG32 code / (c) 2014 M.E. O'Neill / pcg-random.org
Licensed under the Apache License, Version 2.0, which follows. The code was changed.

EOF
if [ -s "$root/.github/licenses/Apache-2.0.txt" ]; then
	cat "$root/.github/licenses/Apache-2.0.txt" >> "$licenses"
else
	fail "The license of PCG is missing: .github/licenses/Apache-2.0.txt"
fi

title "Runtime libraries of the compilers"
cat >> "$licenses" << 'EOF'
Windows: contains parts of the Microsoft Visual C++ runtime, distributed under the license terms of Visual Studio.
Linux: contains parts of libstdc++ and libgcc (GPL version 3 with the GCC Runtime Library Exception 3.1, which allows
this use under any license).
Android: contains parts of the compiler runtime and headers of LLVM (Apache License 2.0 with LLVM Exceptions, which asks
for no notice in compiled programs). The C++ library itself, libc++_shared.so, is not in this addon.
EOF

# --- Version ----------------------------------------------------------------------------------------------------------

cat > "$addon/VERSION.txt" << EOF
Version: $version
Commit: $commit
godot-cpp: $(git -C "$godot_cpp" rev-parse HEAD 2> /dev/null || echo unknown)
Oldest Godot version: $oldest_godot
EOF
grep -q '^godot-cpp: [0-9a-f]\{40\}$' "$addon/VERSION.txt" || fail "Can't read the commit of godot-cpp."

# --- Archive ----------------------------------------------------------------------------------------------------------

if [ "$errors" -gt 0 ]; then
	echo "The addon was not packaged: $errors errors."
	exit 1
fi
(cd "$out" && zip -qr9X GodotVoxelExtension.zip addons && sha256sum GodotVoxelExtension.zip > GodotVoxelExtension.zip.sha256) ||
	die "Can't make the archive."

summary="${GITHUB_STEP_SUMMARY:-/dev/stdout}"
{
	echo "### Addon"
	echo '```'
	cat "$addon/VERSION.txt"
	cat "$out/GodotVoxelExtension.zip.sha256"
	echo '```'
	echo "| File | Size (bytes) |"
	echo "|---|---:|"
	for file in "$out/GodotVoxelExtension.zip" "$addon"/bin/*; do
		echo "| $(basename "$file") | $(wc -c < "$file") |"
	done
} >> "$summary"
echo "The addon was packaged."
