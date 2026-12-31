#!/usr/bin/env bash
# Changes the page of a published release: attaches the addon, and adds its notes to the text. This is the only script
# that writes to a release. It never creates or deletes a release or a tag. Fork addition, see "Releases" in FORK.md.
#
# Usage: release_page.sh [--dry-run] <command>
#   find               Prints the ID of the published release, or nothing if there is none.
#   publish <folder>   Attaches the addon in the folder (the artifact "GodotVoxelExtension"), then adds the notes.
#   notes              Only adds or replaces the notes.
# With --dry-run, it reads and checks everything, but changes nothing.
#
# Environment variables:
#   TAG                Tag of the release, like v0.2.1.
#   GITHUB_REPOSITORY  Owner and name of the repository.
#   GH_TOKEN           Token for `gh`. To change a release, it needs "contents: write".
#   NOTES_FILE         Default: RELEASE_NOTES.md of this repository.
#   COMMIT             (publish) Full hash of the commit the addon was built from.
#   REPLACE_FILES      (publish) "true" replaces the files of a release that is complete already. Default: false.
#
# `publish` checks everything it can before the first change. Text from the release is only handled in files, it is never
# part of a command and never printed to the log, where GitHub would obey lines that start with "::".
set -uo pipefail

scripts="$(cd "$(dirname "$0")" && pwd)"
dry_run=0
if [ "${1-}" = "--dry-run" ]; then
	dry_run=1
	shift
fi
export TAG="${TAG-}"
repository="${GITHUB_REPOSITORY:?}"
notes_file="${NOTES_FILE:-$scripts/../../RELEASE_NOTES.md}"
summary="${GITHUB_STEP_SUMMARY:-/dev/stdout}"

die() {
	echo "::error::$*" >&2
	exit 1
}
say() {
	local prefix=""
	[ "$dry_run" -eq 0 ] || prefix="Dry run: "
	echo "$prefix$*"
	echo "- $prefix$*" >> "$summary"
}
retry() {
	bash "$scripts/../actions/retry.sh" "$@"
}
# Only for commands that change something
change() {
	if [ "$dry_run" -eq 1 ]; then
		echo "Dry run, not done: $*"
	else
		"$@"
	fi
}

[[ "$TAG" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || die "\"$TAG\" is not a version like v1.2.3."
work="$(mktemp -d)" || exit 1
trap 'rm -rf "$work"' EXIT

# Not `releases/tags/<tag>`: there, "no release" can't be told from an error without reading the message
find_release() {
	local ids
	ids="$(retry gh api --paginate "repos/$repository/releases?per_page=100" \
		--jq ".[] | select(.tag_name == \"$TAG\" and .draft == false) | .id")" || die "Can't read the releases of $repository."
	[[ "$ids" =~ ^[0-9]*$ ]] || die "There is more than one release for $TAG."
	echo "$ids"
}
need_release() {
	release="$(find_release)" || exit 1
	[ -n "$release" ] || die "$TAG has no published release. Publish it first, then start this again."
}

# Makes $work/new_text from the text that is on the page now
make_text() {
	retry gh api "repos/$repository/releases/$release" --jq '.body // ""' > "$work/text_and_newline" ||
		die "Can't read the text of the release."
	# `gh` adds a newline
	head -c -1 "$work/text_and_newline" > "$work/text" || exit 1
	bash "$scripts/release_notes.sh" show "$TAG" "$notes_file" "$work/text" > "$work/new_text" || exit 1
	has_notes="$(bash "$scripts/release_notes.sh" has "$work/text")" || exit 1
}
write_text() {
	change retry gh api --silent -X PATCH "repos/$repository/releases/$release" -F "body=@$work/new_text" ||
		die "Can't change the text of the release."
}

list_files() {
	retry gh api --paginate "repos/$repository/releases/$release/assets?per_page=100" \
		--jq '.[] | [.id, .name, .state, .size, .digest // ""] | @tsv' > "$work/files" ||
		die "Can't read the files of the release."
}
upload() { # <file>
	local name size digest
	name="$(basename "$1")"
	# --clobber: a try that broke off can leave a part of the file behind
	change retry gh release upload "$TAG" "$1" --clobber -R "$repository" || die "Can't upload $name."
	[ "$dry_run" -eq 0 ] || return 0
	list_files
	size="$(($(wc -c < "$1")))"
	digest="sha256:$(sha256sum "$1" | cut -c 1-64)"
	# The digest is empty if GitHub does not give one
	awk -F '\t' -v name="$name" -v size="$size" -v digest="$digest" '
		$2 == name && $3 == "uploaded" && $4 == size && ($5 == "" || $5 == digest) { found = 1 }
		END { exit !found }' "$work/files" || die "$name on the page of the release is not the one that was sent."
	say "Attached \`$name\` ($size bytes)."
}

publish() { # <folder>
	local folder="$1" version_file tag_commit file name actions action what
	[[ "${COMMIT-}" =~ ^[0-9a-f]{40}$ ]] || die "\"${COMMIT-}\" is not the full hash of a commit."

	# The addon
	(cd "$folder" && sha256sum --status -c GodotVoxelExtension.zip.sha256) ||
		die "The archive in $folder does not fit its checksum, or one of them is missing."
	version_file="$(unzip -p "$folder/GodotVoxelExtension.zip" addons/zylann.voxel/VERSION.txt | tr -d '\r')" ||
		die "The archive has no VERSION.txt."
	grep -qxF "Version: $TAG" <<< "$version_file" || die "The addon is not of version $TAG."
	grep -qxF "Commit: $COMMIT" <<< "$version_file" || die "The addon is not of commit $COMMIT."
	name="voxel-tools-dw-${TAG#v}.zip"
	file="$folder/upload/$name"
	mkdir -p "$folder/upload" && cp "$folder/GodotVoxelExtension.zip" "$file" &&
		printf '%s  %s\n' "$(sha256sum "$file" | cut -c 1-64)" "$name" > "$file.sha256" || die "Can't make $file."

	# The release. The tag can have been moved since the build started.
	need_release
	tag_commit="$(retry gh api "repos/$repository/commits/tags/$TAG" --jq .sha)" || die "Can't read the commit of $TAG."
	[ "$tag_commit" = "$COMMIT" ] ||
		die "$TAG points to $tag_commit, but the addon was built from $COMMIT. Start a new run on the tag."
	make_text
	list_files
	actions="$(bash "$scripts/release_files.sh" "$name" "${REPLACE_FILES:-false}" < "$work/files")" || exit 1

	# From here on, the page changes
	echo "### Release $TAG" >> "$summary"
	if [ "$actions" = keep ]; then
		say "The release is complete already: its files were not replaced. To replace them, start this by hand on the tag" \
			"with \`replace_files\`."
	else
		while IFS=$'\t' read -r action what; do
			case "$action $what" in
				"upload archive") upload "$file" ;;
				"upload checksum") upload "$file.sha256" ;;
				"delete "*)
					change gh api --silent -X DELETE "repos/$repository/releases/assets/$what" ||
						die "Can't delete the old file $what of the release."
					;;
				*) die "Unexpected action: $action $what" ;;
			esac
		done <<< "$actions"
	fi

	# Read again, somebody can have changed it in the meantime
	make_text
	if [ "$has_notes" = yes ]; then
		say "The text has notes already, they were not changed. To replace them, start this by hand with \`notes_for\`."
	else
		write_text
		say "Added the notes to the text."
	fi
}

notes() {
	need_release
	make_text
	echo "### Release $TAG" >> "$summary"
	if cmp -s "$work/text" "$work/new_text"; then
		say "The text has these notes already, nothing was changed."
	else
		write_text
		say "Updated the notes in the text."
	fi
}

case "${1-} $#" in
	"find 1") find_release ;;
	"publish 2") publish "$2" ;;
	"notes 1") notes ;;
	*)
		echo "Usage: release_page.sh [--dry-run] find | publish <folder> | notes" >&2
		exit 2
		;;
esac
