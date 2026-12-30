#!/usr/bin/env bash
# Checks that package_addon.sh accepts a right set of libraries and refuses wrong ones, with small prepared files.
# Needs a C compiler, readelf and zip, on Linux. GODOT_CPP is the folder of godot-cpp.
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
GODOT_CPP="$(cd "${GODOT_CPP:-$root/thirdparty/godot-cpp}" && pwd)"
export GODOT_CPP
export COMMIT=0123456789abcdef0123456789abcdef01234567
export GITHUB_STEP_SUMMARY=/dev/null
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
failed=0

# <file> <text in it> <page size>
make_library() {
	echo "const char text[] = \"$2\";" | cc -shared -nostdlib -x c - -o "$1" -Wl,-z,max-page-size="$3"
}

# Makes a copy of the sources and a right set of libraries in $case_dir
prepare() {
	case_dir="$work/case"
	rm -rf "$case_dir"
	mkdir -p "$case_dir/source/project/addons" "$case_dir/source/.github" "$case_dir/source/tests" "$case_dir/bin"
	local source="$case_dir/source"
	cp -r "$root/project/addons/zylann.voxel" "$source/project/addons/"
	cp -r "$root/.github/licenses" "$source/.github/"
	cp "$root/LICENSE.md" "$source/"
	cp "$root/tests/tests.cpp" "$source/tests/"
	(cd "$root" && find thirdparty -name godot-cpp -prune -o -type f \( -iname 'LICENSE*' -o -name FastNoiseLite.h -o -name VERSION.txt \) -print) |
		while IFS= read -r file; do
			mkdir -p "$source/$(dirname "$file")"
			cp "$root/$file" "$source/$file"
		done
	mkdir -p "$source/util/godot/core" "$source/meshers/transvoxel"
	cp "$root/util/godot/core/random_pcg.cpp" "$source/util/godot/core/"
	cp "$root/meshers/transvoxel/transvoxel_tables.cpp" "$source/meshers/transvoxel/"
	local name
	for name in $(grep -oE '\./bin/[^"]+' "$source/project/addons/zylann.voxel/voxel.gdextension-release" | sed 's|.*/||'); do
		cp "$work/good" "$case_dir/bin/$name"
	done
}

# <description> <expected error, or nothing if it must pass>
check() {
	local output status=0
	output="$(SOURCE_ROOT="$case_dir/source" bash "$root/.github/scripts/package_addon.sh" "$case_dir/bin" "$case_dir/out" 2>&1)" ||
		status=$?
	# Not as annotations of the workflow
	output="${output//::error::/error: }"
	if [ -z "$2" ]; then
		if [ "$status" -eq 0 ] && [ -s "$case_dir/out/GodotVoxelExtension.zip" ]; then
			echo "OK: $1 is accepted."
			return
		fi
	elif [ "$status" -ne 0 ] && [ ! -e "$case_dir/out/GodotVoxelExtension.zip" ] && grep -qF -- "$2" <<< "$output" &&
		[ "$(grep -c '^error: ' <<< "$output")" -eq 1 ]; then
		echo "OK: $1 is refused: $(grep '^error: ' <<< "$output")"
		return
	fi
	echo "::error::Unexpected result (exit code $status) for: $1"
	echo "$output"
	failed=1
}

make_library "$work/good" "$COMMIT" 0x4000
make_library "$work/other_commit" "76543210fedcba9876543210fedcba9876543210" 0x4000
make_library "$work/4kb" "$COMMIT" 0x1000
make_library "$work/with_tests" "$COMMIT test_box3i_intersects" 0x4000

prepare
echo "not for the addon" > "$case_dir/source/project/addons/zylann.voxel/notes.txt"
check "a right set of libraries" ""
expected="$(cd "$root/project/addons/zylann.voxel" && {
	find editor/icons -name '*.svg'
	grep -oE '\./bin/[^"]+' voxel.gdextension-release | sed 's|^\./||'
	printf '%s\n' LICENSE.md THIRD_PARTY_LICENSES.txt VERSION.txt voxel.gdextension voxel.gdextension.uid
} | sort)"
if ! diff <(echo "$expected") <(cd "$case_dir/out/addons/zylann.voxel" && find . -type f | sed 's|^\./||' | sort); then
	echo "::error::The addon does not contain exactly the expected files."
	failed=1
fi
if ! (cd "$case_dir/out" && sha256sum --quiet -c GodotVoxelExtension.zip.sha256); then
	echo "::error::The checksum is wrong."
	failed=1
fi

prepare
cp "$work/other_commit" "$case_dir/bin/libvoxel.linux.editor.x86_64.so"
check "a library of another commit" "bin/libvoxel.linux.editor.x86_64.so was not built from commit"

prepare
rm "$case_dir/bin/libvoxel.windows.template_release.x86_64.dll"
check "a missing library" "names bin/libvoxel.windows.template_release.x86_64.dll, which is missing"

prepare
cp "$work/good" "$case_dir/bin/libvoxel.web.editor.wasm32.wasm"
check "a library that is not listed" "does not name bin/libvoxel.web.editor.wasm32.wasm"

prepare
cp "$work/4kb" "$case_dir/bin/libvoxel.android.template_release.arm64.so"
check "an Android library aligned to 4 KB" "libvoxel.android.template_release.arm64.so has a segment aligned to 0x1000"

prepare
cp "$work/with_tests" "$case_dir/bin/libvoxel.linux.template_release.arm64.so"
check "a library with the unit tests" "contains the unit tests"

prepare
rm "$case_dir/source/thirdparty/lz4/LICENSE"
check "a missing license" "The license of LZ4 is missing"

prepare
mkdir "$case_dir/source/thirdparty/new_library"
check "a third-party folder without an entry" "thirdparty/new_library has no entry"

prepare
sed -i 's/^compatibility_minimum.*/compatibility_minimum = "4.1"/' "$case_dir/source/project/addons/zylann.voxel/voxel.gdextension-release"
check "a wrong oldest version of Godot" "has compatibility_minimum \"4.1\""

prepare
sed -i '/^linux.release.arm64/d' "$case_dir/source/project/addons/zylann.voxel/voxel.gdextension-release"
rm "$case_dir/bin/libvoxel.linux.template_release.arm64.so"
check "a missing entry" "has no entry linux.release.arm64"

exit "$failed"
