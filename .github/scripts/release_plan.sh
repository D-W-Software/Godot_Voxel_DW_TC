#!/usr/bin/env bash
# Decides what a run of extension_release.yml does. Prints two lines for $GITHUB_OUTPUT:
#   mode=trial     Make and test the addon, change no release.
#   mode=release   The same, then change the page of the release `tag`.
#   mode=notes     Build nothing, only update the notes of the release `tag`.
#   tag=<tag>      Empty for a trial.
# Fork addition, see "Releases" in FORK.md.
#
# Environment variables:
#   EVENT              Event that started the workflow: "release" or "workflow_dispatch".
#   REF_TYPE, REF_NAME "branch" or "tag" that the run is on, and its name.
#   NOTES_FOR          Inputs of a manual start. Empty if a release started it.
#   REPLACE_FILES
#   GITHUB_REPOSITORY, GH_TOKEN: see release_page.sh
set -uo pipefail

die() {
	echo "::error::$*" >&2
	exit 1
}
decide() { # <mode> [tag]
	printf 'mode=%s\ntag=%s\n' "$1" "${2-}"
	exit 0
}
is_version() {
	[[ "$1" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]]
}

event="${EVENT-}"
ref="${REF_TYPE-} ${REF_NAME-}"
notes_for="${NOTES_FOR-}"
replace_files="${REPLACE_FILES:-false}"
[[ "$replace_files" =~ ^(true|false)$ ]] || die "replace_files must be true or false."

case "$event ${REF_TYPE-}" in
	"release tag" | "workflow_dispatch tag" | "workflow_dispatch branch") ;;
	*) die "Unexpected event: \"$event\" on a \"${REF_TYPE-}\"." ;;
esac

if [ -n "$notes_for" ]; then
	is_version "$notes_for" || die "notes_for is not a version like v1.2.3."
	[ "$replace_files" = false ] || die "replace_files does nothing together with notes_for. Use one of them."
	decide notes "$notes_for"
fi

if [ "${REF_TYPE-}" = tag ] && is_version "$REF_NAME"; then
	# If a release started this, there is one
	[ "$event" != release ] || decide release "$REF_NAME"
	id="$(TAG="$REF_NAME" bash "$(dirname "$0")/release_page.sh" find)" || exit 1
	[ -z "$id" ] || decide release "$REF_NAME"
	echo "::warning::$REF_NAME has no published release, so this is only a trial. Start it again after publishing." >&2
fi
[ "$replace_files" = false ] || die "replace_files needs a version tag with a published release. This run is on the $ref."
[ "${REF_TYPE-}" = branch ] || echo "::notice::This run changes no release." >&2
decide trial
