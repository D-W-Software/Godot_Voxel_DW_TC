#!/usr/bin/env bash
# The rules for the files of a release when the workflow runs again. Only reads a list and prints what to do.
# Fork addition, see "Releases" in FORK.md.
#
# Usage: release_files.sh <name of the archive> <replace_files: true or false> < list
#   The list has a line for each file of the release: ID, name and state ("uploaded" if it is complete), separated by
#   tabs. More columns are ignored.
#
# Prints either "keep": the release is complete, change nothing. Or what to do, in this order:
#   delete<tab><ID>
#   upload<tab>archive
#   upload<tab>checksum
# The checksum is uploaded last and deleted first. So if a run stops in between, there is never a checksum beside an
# archive it was not made for, and a release that has both files is complete. Other files are never deleted.
set -uo pipefail

die() {
	echo "::error::$*" >&2
	exit 1
}
[ $# -eq 2 ] || die "Usage: release_files.sh <name of the archive> <true or false>"
archive="$1"
[[ "$2" =~ ^(true|false)$ ]] || die "replace_files must be true or false, not \"$2\"."
replace="$2"

archive_id=""
checksum_id=""
complete=0
while IFS=$'\t' read -r id name state _; do
	[[ "$id" =~ ^[0-9]+$ && -n "$name" && -n "$state" ]] || die "release_files.sh can't read the list of files."
	case "$name" in
		"$archive") archive_id="$id" ;;
		"$archive.sha256") checksum_id="$id" ;;
		*) continue ;;
	esac
	# GitHub keeps files whose upload broke off, in another state
	[ "$state" != uploaded ] || complete=$((complete + 1))
done

if [ "$complete" -eq 2 ] && [ "$replace" = false ]; then
	echo "keep"
	exit 0
fi
[ -z "$checksum_id" ] || printf 'delete\t%s\n' "$checksum_id"
[ -z "$archive_id" ] || printf 'delete\t%s\n' "$archive_id"
printf 'upload\tarchive\nupload\tchecksum\n'
