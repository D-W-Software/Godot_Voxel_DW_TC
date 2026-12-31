#!/usr/bin/env bash
# Checks the scripts that put the addon and its notes on the page of a release: release_plan.sh, release_notes.sh,
# release_files.sh and release_page.sh. Uses a fake `gh`, so it needs no network and changes nothing on GitHub.
# Needs zip or python3, unzip and sha256sum.
set -uo pipefail

scripts="$(cd "$(dirname "$0")" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
failed=0
passed=0

ok() {
	passed=$((passed + 1))
	echo "OK: $1"
}
bad() {
	failed=$((failed + 1))
	# Not as annotations of the workflow
	echo "FAILED: $1"
	[ $# -lt 2 ] || sed 's/::\(error\|warning\|notice\)::/\1: /; s/^/    /' <<< "$2"
}
# <description> <expected file> <file>: must be the same, byte for byte
same() {
	if cmp -s "$2" "$3"; then ok "$1"; else bad "$1" "$(diff <(cat -A "$2") <(cat -A "$3"))"; fi
}
# <description> <expected text> <text>
equal() {
	if [ "$2" = "$3" ]; then ok "$1"; else bad "$1" "expected: $2"$'\n'"got: $3"; fi
}
# <description> <expected error> <command...>: must fail with this error, and print nothing else on stdout
refuses() {
	local description="$1" expected="$2" status=0
	shift 2
	"$@" > "$work/stdout" 2> "$work/stderr" || status=$?
	if [ "$status" -ne 0 ] && [ ! -s "$work/stdout" ] && grep -qF -- "$expected" "$work/stderr"; then
		ok "$description"
	else
		bad "$description (exit code $status)" "$(cat "$work/stdout" "$work/stderr")"
	fi
}

start='<!-- release-notes:start -->'
end='<!-- release-notes:end -->'

# --- release_notes.sh -------------------------------------------------------------------------------------------------

notes() { bash "$scripts/release_notes.sh" "$@"; }

cat > "$work/notes.md" << 'EOT'
# Release Notes

Text above the versions.

## v0.2.1

The addon.

### What Projects Must Change

- Use `$HOME`, `$(id)`, \n, \\1, & and %s.

```sh
## v9.9.9
~~~
```

### New

- An option.


## v0.2.10

### What Projects Must Change

- Of the tenth.

## v0.2.0

### What Projects Must Change

- Nothing: ä ö 漢字.
EOT
cat > "$work/part.md" << 'EOT'
The addon.

### What Projects Must Change

- Use `$HOME`, `$(id)`, \n, \\1, & and %s.

```sh
## v9.9.9
~~~
```

### New

- An option.
EOT
block() { printf '%s\n' "$start"; cat "$work/part.md"; printf '%s\n' "$end"; }

equal "versions are listed, without headings in code" $'v0.2.1\nv0.2.10\nv0.2.0' "$(notes list "$work/notes.md")"

block > "$work/expected"
notes show v0.2.1 "$work/notes.md" > "$work/result"
same "notes alone" "$work/expected" "$work/result"
: > "$work/empty"
notes show v0.2.1 "$work/notes.md" "$work/empty" > "$work/result"
same "an empty text" "$work/expected" "$work/result"
{ printf '%s\n' "$start"; printf '### What Projects Must Change\n\n- Nothing: ä ö 漢字.\n'; printf '%s\n' "$end"; } > "$work/expected"
notes show v0.2.0 "$work/notes.md" > "$work/result"
same "the last version of the file" "$work/expected" "$work/result"
sed 's/$/\r/' "$work/notes.md" > "$work/notes_crlf.md"
block > "$work/expected"
notes show v0.2.1 "$work/notes_crlf.md" > "$work/result"
same "a file with Windows line endings gives the same notes" "$work/expected" "$work/result"

# As agent-flow writes it: no newline at the end. With what a shell, sed, awk or printf could change.
printf '%s' 'Saves "all" & more: `rm -rf $HOME` $(touch pwned) ${x} \n \t \\ \1 & %s %d %% * ? [a] !! ~ '"'"'q'"'"' ä 漢字 🚢 <b>x</b> <!-- other -->

- A feature (#1)
	tab, two spaces at the end  

::error::not a command

Release pull request: #5' > "$work/text"
{ cat "$work/text"; printf '\n\n'; block; } > "$work/expected"
notes show v0.2.1 "$work/notes.md" "$work/text" > "$work/first"
same "a text without markers and special characters stays the same" "$work/expected" "$work/first"
notes show v0.2.1 "$work/notes.md" "$work/first" > "$work/result"
same "running again changes nothing" "$work/first" "$work/result"

{ cat "$work/text"; printf '\n\n%s\nold & \\1\n## old\n%s\n\nBelow, by a person.  \n\n' "$start" "$end"; } > "$work/old"
{ cat "$work/text"; printf '\n\n'; block; printf '\nBelow, by a person.  \n\n'; } > "$work/expected"
notes show v0.2.1 "$work/notes.md" "$work/old" > "$work/result"
same "only what is between the markers is replaced" "$work/expected" "$work/result"
{ cat "$work/text"; printf '\n\n%s\nold\n%s' "$start" "$end"; } > "$work/old"
notes show v0.2.1 "$work/notes.md" "$work/old" > "$work/result"
same "the end marker is the end of the text, without a newline" "$work/first" "$work/result"
{ sed 's/$/\r/' "$work/text"; printf '\n%s\r\nold\r\n%s\r\nBelow\r\n' "$start" "$end"; } > "$work/old"
{ sed 's/$/\r/' "$work/text"; printf '\n'; block; printf 'Below\r\n'; } > "$work/expected"
notes show v0.2.1 "$work/notes.md" "$work/old" > "$work/result"
same "a text with Windows line endings keeps them" "$work/expected" "$work/result"

equal "a text without notes" "no" "$(notes has "$work/text")"
equal "a text with notes" "yes" "$(notes has "$work/first")"

broken="the markers of the notes are broken"
# <description> <text, for printf>
broken_text() {
	# shellcheck disable=SC2059
	printf "$2" > "$work/broken"
	refuses "$1" "$broken" notes show v0.2.1 "$work/notes.md" "$work/broken"
	refuses "$1 (has)" "$broken" notes has "$work/broken"
}
broken_text "only the start marker" "a\n$start\nb\n"
broken_text "only the end marker" "a\n$end\nb\n"
broken_text "markers in the wrong order" "$end\na\n$start\n"
broken_text "two pairs of markers" "$start\na\n$end\n$start\nb\n$end\n"
broken_text "two start markers" "$start\n$start\nb\n$end\n"
broken_text "a marker inside a line" "a $start\nb\n$end\n"
broken_text "a third marker inside a line" "$start\na\n$end\nb $start\n"
broken_text "both markers in one line" "$start b $end\n"

refuses "a version without notes" "has no part \"## v0.3.0\"" notes show v0.3.0 "$work/notes.md"
refuses "v0.2.10 is not v0.2.1" "has no part \"## v0.2.1\"" notes show v0.2.1 <(sed '/^## v0.2.1$/d' "$work/notes.md")
refuses "a name that is no version" "is not a version" notes show 'v0.2.1; id' "$work/notes.md"
refuses "a version with a line break" "is not a version" notes show $'v0.2.1\nv0.2.0' "$work/notes.md"
refuses "a missing file" "can't read" notes show v0.2.1 "$work/nothing.md"
refuses "a missing text" "can't read" notes show v0.2.1 "$work/notes.md" "$work/nothing.md"

# <description> <expected error> <file, for printf>
broken_notes() {
	# shellcheck disable=SC2059
	printf "$3" > "$work/broken.md"
	refuses "$1" "$2" notes show v0.2.1 "$work/broken.md"
}
must='### What Projects Must Change'
broken_notes "a version that is there twice" "twice" "## v0.2.1\n$must\n- a\n## v0.2.1\n$must\n- b\n"
broken_notes "a part without the changes" "needs one part \"$must\"" "## v0.2.1\n- a\n## v0.2.0\n$must\n- b\n"
broken_notes "a part with the changes only in code" "needs one part \"$must\"" "## v0.2.1\n\`\`\`\n$must\n- b\n\`\`\`\n"
broken_notes "nothing below the changes" "is empty" "## v0.2.1\n$must\n\n### New\n- b\n## v0.2.0\n$must\n- c\n"
broken_notes "code that does not end" "does not end" "## v0.2.1\n$must\n\`\`\`\n- b\n## v0.2.0\n$must\n- c\n"
broken_notes "a marker in the notes" "contains a marker" "## v0.2.1\n$must\n- b $end\n"
broken_notes "a heading that is no version" "is not a version" "## v0.2.1\n$must\n- b\n## 0.2.0\n$must\n- c\n"
{ printf '## v0.2.1\n%s\n' "$must"; head -c 125000 /dev/zero | tr '\0' x; } > "$work/broken.md"
refuses "a text that is too long for GitHub" "too long" notes show v0.2.1 "$work/broken.md"

# --- release_files.sh -------------------------------------------------------------------------------------------------

zip_name=voxel-tools-dw-0.2.1.zip
# <description> <replace_files> <list, for printf> <expected>
files() {
	# shellcheck disable=SC2059
	equal "files: $1" "$(printf "$4")" "$(printf "$3" | bash "$scripts/release_files.sh" "$zip_name" "$2" 2>&1)"
}
upload='upload\tarchive\nupload\tchecksum'
other='9\tnotes.pdf\tuploaded\n8\tother-0.2.1.zip\tuploaded\n'
files "none" false "" "$upload"
files "none, replace_files" true "" "$upload"
files "only others" false "$other" "$upload"
files "only the archive" false "$other"'1\t'$zip_name'\tuploaded\n' "delete\t1\n$upload"
files "both" false '1\t'$zip_name'\tuploaded\n2\t'$zip_name'.sha256\tuploaded\n'"$other" "keep"
files "both, replace_files: the checksum is deleted first" true \
	'1\t'$zip_name'\tuploaded\n2\t'$zip_name'.sha256\tuploaded\n'"$other" "delete\t2\ndelete\t1\n$upload"
files "only the checksum" false '2\t'$zip_name'.sha256\tuploaded\n' "delete\t2\n$upload"
files "both, the archive half uploaded" false '1\t'$zip_name'\tstarter\n2\t'$zip_name'.sha256\tuploaded\n' "delete\t2\ndelete\t1\n$upload"
files "both, the checksum half uploaded" false '1\t'$zip_name'\tuploaded\n2\t'$zip_name'.sha256\tstarter\n' "delete\t2\ndelete\t1\n$upload"
refuses "files: replace_files is neither true nor false" "must be true or false" bash "$scripts/release_files.sh" "$zip_name" yes < /dev/null
refuses "files: a line that is no file" "can't read the list" bash "$scripts/release_files.sh" "$zip_name" false <<< '{"message":"Not Found"}'

# --- Fake GitHub ------------------------------------------------------------------------------------------------------
# State in $hub: `releases` (id, tag, published or draft), `commit` of the tag, `body`, `assets` (id, name, state, size,
# digest), `log` of all changes. `fail` has a part of the arguments of the calls that must fail.

mkdir -p "$work/bin"
cat > "$work/bin/gh" << 'EOT'
#!/usr/bin/env bash
set -euo pipefail
all="$*"
size() { wc -c < "$1" | tr -d ' '; }
add_asset() { # <file> <state> <digest>
	next=$(($(cat "$hub/next") + 1))
	echo "$next" > "$hub/next"
	printf '%s\t%s\t%s\t%s\t%s\n' "$next" "$(basename "$1")" "$2" "$(size "$1")" "$3" >> "$hub/assets"
}
drop_asset() { # <column> <value>
	awk -F '\t' -v column="$1" -v value="$2" '$column != value' "$hub/assets" > "$hub/assets.new"
	mv "$hub/assets.new" "$hub/assets"
}
if [ -s "$hub/fail" ] && grep -qF -- "$(cat "$hub/fail")" <<< "$all"; then
	case "$all" in
		"release upload"*) drop_asset 2 "$(basename "$4")"; add_asset "$4" starter ""; echo "broken $(basename "$4")" >> "$hub/log" ;;
	esac
	# Like the real one: the answer is on stdout
	echo '{"message":"Server Error","status":"500"}'
	echo "gh: Server Error (HTTP 500)" >&2
	exit 1
fi
case "$all" in
	# It can't run the filter, but one that takes drafts too must not pass
	"api --paginate repos/o/r/releases?per_page=100 --jq "*".draft == false"*)
		awk -F '\t' -v tag="$TAG" '$2 == tag && $3 == "published" { print $1 }' "$hub/releases" ;;
	"api repos/o/r/commits/tags/$TAG --jq .sha") cat "$hub/commit" ;;
	"api repos/o/r/releases/7 --jq "*) cat "$hub/body"; echo ;;
	"api --paginate repos/o/r/releases/7/assets?per_page=100 --jq "*) cat "$hub/assets" ;;
	"api --silent -X DELETE repos/o/r/releases/assets/"*)
		grep -q "^${all##*/}	" "$hub/assets"
		echo "delete $(awk -F '\t' -v id="${all##*/}" '$1 == id { print $2 }' "$hub/assets")" >> "$hub/log"
		drop_asset 1 "${all##*/}" ;;
	"api --silent -X PATCH repos/o/r/releases/7 -F body=@"*)
		cp "${all#*body=@}" "$hub/body"; echo "text" >> "$hub/log" ;;
	"release upload $TAG "*" --clobber -R o/r")
		drop_asset 2 "$(basename "$4")"
		digest="sha256:$(sha256sum "$4" | cut -c 1-64)"
		[ ! -e "$hub/damage" ] || digest="sha256:damaged"
		add_asset "$4" uploaded "$digest"
		echo "upload $(basename "$4")" >> "$hub/log" ;;
	*) echo "unexpected call of gh: $all" >&2; exit 99 ;;
esac
EOT
chmod +x "$work/bin/gh"
export PATH="$work/bin:$PATH" hub="$work/hub" RETRY_TRIES=2 RETRY_PAUSE=0
export GITHUB_REPOSITORY=o/r GITHUB_STEP_SUMMARY="$work/summary"
export COMMIT=0123456789abcdef0123456789abcdef01234567 TAG=v0.2.1

# A release as agent-flow makes it, and an addon as the job `dist` makes it
prepare() {
	rm -rf "$hub" "$work/package" "$work/summary"
	mkdir -p "$hub" "$work/package"
	printf '6\tv0.2.0\tpublished\n7\tv0.2.1\tpublished\n' > "$hub/releases"
	echo "$COMMIT" > "$hub/commit"
	cp "$work/text" "$hub/body"
	printf '50\tother.zip\tuploaded\t3\tsha256:x\n' > "$hub/assets"
	echo 100 > "$hub/next"
	: > "$hub/log"
	: > "$hub/fail"
	make_addon "v0.2.1" "$COMMIT"
}
# <version> <commit>
make_addon() {
	rm -rf "$work/package"
	mkdir -p "$work/package/addons/zylann.voxel"
	printf 'Version: %s\nCommit: %s\n' "$1" "$2" > "$work/package/addons/zylann.voxel/VERSION.txt"
	(cd "$work/package" && if command -v zip > /dev/null; then zip -qr GodotVoxelExtension.zip addons; else
		"${PYTHON:-python3}" -m zipfile -c GodotVoxelExtension.zip addons; fi &&
		sha256sum GodotVoxelExtension.zip > GodotVoxelExtension.zip.sha256)
}
page() { NOTES_FILE="$work/notes.md" bash "$scripts/release_page.sh" "$@"; }
publish() { page publish "$work/package"; }
# <description> <expected changes, for printf>: publishing works and makes these changes
publishes() {
	local output status=0
	: > "$hub/log"
	output="$(publish 2>&1)" || status=$?
	# shellcheck disable=SC2059
	if [ "$status" -eq 0 ] && [ "$(cat "$hub/log")" = "$(printf "$2")" ]; then
		ok "publish: $1"
	else
		bad "publish: $1 (exit code $status)" "$output"$'\nchanges:\n'"$(cat "$hub/log")"
	fi
}
# <description> <expected error> <expected changes, for printf> [command...]: fails after these changes
stops() {
	local description="$1" expected="$2" changes="$3" output status=0
	shift 3
	[ $# -gt 0 ] || set -- publish
	: > "$hub/log"
	output="$("$@" 2>&1)" || status=$?
	# shellcheck disable=SC2059
	if [ "$status" -ne 0 ] && [ "$status" -ne 99 ] && grep -qF -- "$expected" <<< "$output" &&
		[ "$(cat "$hub/log")" = "$(printf "$changes")" ]; then
		ok "stops: $description"
	else
		bad "stops: $description (exit code $status)" "$output"$'\nchanges:\n'"$(cat "$hub/log")"
	fi
}
names() { cut -f 2,3 "$hub/assets" | tr '\t\n' ' ,'; }
complete="other.zip uploaded,$zip_name uploaded,$zip_name.sha256 uploaded,"

# --- release_page.sh publish ------------------------------------------------------------------------------------------

both="upload $zip_name\nupload $zip_name.sha256"
prepare
publishes "a new release" "$both\ntext"
equal "the release is complete, other files stay" "$complete" "$(names)"
same "the text of the release" "$work/first" "$hub/body"
equal "the checksum names the file of the release" "$(cut -c 1-64 "$work/package/GodotVoxelExtension.zip.sha256")  $zip_name" \
	"$(cat "$work/package/upload/$zip_name.sha256")"
cp "$hub/assets" "$work/assets"
publishes "again: nothing is replaced" ""
same "the files are the same ones" "$work/assets" "$hub/assets"
if grep -q "complete already" "$work/summary"; then ok "the run says so"; else bad "the run says so" "$(cat "$work/summary")"; fi
REPLACE_FILES=true publishes "again with replace_files" "delete $zip_name.sha256\ndelete $zip_name\n$both"
equal "the release is complete again" "$complete" "$(names)"
sed -i 's/An option/A corrected option/' "$hub/body"
cp "$hub/body" "$work/corrected"
REPLACE_FILES=true publishes "again after the notes were corrected" "delete $zip_name.sha256\ndelete $zip_name\n$both"
same "the correction stays" "$work/corrected" "$hub/body"

prepare
page --dry-run publish "$work/package" > "$work/result" 2>&1
equal "a dry run succeeds" "0" "$?"
equal "a dry run changes nothing" "" "$(cat "$hub/log")"

prepare
echo "$zip_name --clobber" > "$hub/fail"
stops "the upload of the archive breaks off" "Server Error" "broken $zip_name\nbroken $zip_name"
equal "only half an archive is there" "other.zip uploaded,$zip_name starter," "$(names)"
: > "$hub/fail"
publishes "again after half an archive" "delete $zip_name\n$both\ntext"
equal "the release is complete after that" "$complete" "$(names)"

prepare
echo "$zip_name.sha256 --clobber" > "$hub/fail"
stops "the upload of the checksum breaks off" "Server Error" "upload $zip_name\nbroken $zip_name.sha256\nbroken $zip_name.sha256"
: > "$hub/fail"
publishes "again after half a checksum" "delete $zip_name.sha256\ndelete $zip_name\n$both\ntext"

prepare
publish > /dev/null 2>&1
echo "$zip_name --clobber" > "$hub/fail"
REPLACE_FILES=true stops "replacing breaks off" "Server Error" \
	"delete $zip_name.sha256\ndelete $zip_name\nbroken $zip_name\nbroken $zip_name"
equal "no old checksum beside a new archive" "other.zip uploaded,$zip_name starter," "$(names)"

prepare
touch "$hub/damage"
stops "the archive arrives damaged: no checksum" "is not the one that was sent" "upload $zip_name"

prepare
echo "PATCH" > "$hub/fail"
stops "the text can't be changed" "Server Error" "$both"
: > "$hub/fail"
publishes "again: only the text was missing" "text"

prepare
echo 76543210fedcba9876543210fedcba9876543210 > "$hub/commit"
stops "the tag points to another commit" "points to 76543210fedcba9876543210fedcba9876543210" ""
prepare
echo "commits/tags" > "$hub/fail"
stops "GitHub does not tell the commit of the tag" "Can't read the commit" ""
prepare
make_addon "v0.2.1" 76543210fedcba9876543210fedcba9876543210
stops "the addon is from another commit" "not of commit" ""
prepare
make_addon "development build" "$COMMIT"
stops "the addon is a trial" "not of version" ""
prepare
echo x >> "$work/package/GodotVoxelExtension.zip"
stops "the archive does not fit its checksum" "does not fit" ""
prepare
rm "$work/package/GodotVoxelExtension.zip"
stops "there is no archive" "does not fit" ""
prepare
printf '7\tv0.2.1\tdraft\n' > "$hub/releases"
stops "the release is a draft" "has no published release" ""
prepare
echo "releases?per_page" > "$hub/fail"
stops "the releases can't be read" "Can't read the releases" ""
prepare
echo "/assets?per_page" > "$hub/fail"
stops "the files can't be read" "Can't read the files" ""
prepare
echo "releases/7 --jq" > "$hub/fail"
stops "the text can't be read" "Can't read the text" ""
prepare
sed -i '/^## v0.2.1$/d' "$work/notes.md"
stops "the version has no notes" "has no part" ""
sed -i 's/^The addon\.$/## v0.2.1\n\nThe addon./' "$work/notes.md"
prepare
printf '\n%s\n' "$start" >> "$hub/body"
stops "the markers on the page are broken" "$broken" ""
prepare
REPLACE_FILES=yes stops "replace_files is neither true nor false" "must be true or false" ""
TAG='v0.2.1-rc1' stops "a tag that is no version" "is not a version" ""
COMMIT='main' stops "a commit that is none" "not the full hash" ""

# --- release_page.sh notes --------------------------------------------------------------------------------------------

prepare
if page notes > "$work/result" 2>&1; then ok "notes: added"; else bad "notes: added" "$(cat "$work/result")"; fi
equal "notes: only the text changes" "text" "$(cat "$hub/log")"
same "notes: the text of the release" "$work/first" "$hub/body"
sed -i 's/An option/A corrected option/' "$work/notes.md"
page notes > "$work/result" 2>&1
same "notes: a correction replaces them" "$work/corrected" "$hub/body"
: > "$hub/log"
page notes > "$work/result" 2>&1
equal "notes: again changes nothing" "" "$(cat "$hub/log")"
TAG=v0.3.0 stops "notes for a version without a release" "has no published release" "" page notes
prepare
sed -i '/^## v0.2.1$/d' "$work/notes.md"
stops "notes for a version without notes" "has no part" "" page notes
sed -i 's/^The addon\.$/## v0.2.1\n\nThe addon./' "$work/notes.md"

# --- release_plan.sh --------------------------------------------------------------------------------------------------

# <description> <expected mode and tag> <event> <type of ref> <ref> [notes_for] [replace_files]
plan() {
	local output status=0
	output="$(EVENT="$3" REF_TYPE="$4" REF_NAME="$5" NOTES_FOR="${6-}" REPLACE_FILES="${7-}" \
		bash "$scripts/release_plan.sh" 2> "$work/stderr")" || status=$?
	if [ "$status" -eq 0 ]; then
		equal "plan: $1" "$2" "$(tr '\n' ' ' <<< "$output" | sed 's/ *$//')"
	else
		bad "plan: $1 (exit code $status)" "$(cat "$work/stderr")"
	fi
}
# <description> <expected error> <event> <type of ref> <ref> [notes_for] [replace_files]
plan_refuses() {
	EVENT="$3" REF_TYPE="$4" REF_NAME="$5" NOTES_FOR="${6-}" REPLACE_FILES="${7-}" \
		refuses "plan: $1" "$2" bash "$scripts/release_plan.sh"
}
prepare
# TAG is only for the fake GitHub, the plan sets its own
plan "a release was published" "mode=release tag=v0.2.1" release tag v0.2.1
plan "a release with a name that is no version" "mode=trial tag=" release tag v0.2.1-rc1
plan "started on a branch" "mode=trial tag=" workflow_dispatch branch dev "" false
plan "started on a branch with the name of a version" "mode=trial tag=" workflow_dispatch branch v0.2.1 "" false
plan "started on a tag with a release" "mode=release tag=v0.2.1" workflow_dispatch tag v0.2.1 "" false
plan "started on a tag, replace_files" "mode=release tag=v0.2.1" workflow_dispatch tag v0.2.1 "" true
plan "started on a tag without a release" "mode=trial tag=" workflow_dispatch tag v0.2.2 "" false
plan "notes" "mode=notes tag=v0.2.0" workflow_dispatch branch dev v0.2.0 false
plan_refuses "replace_files without a release" "replace_files" workflow_dispatch tag v0.2.2 "" true
plan_refuses "replace_files on a branch" "replace_files" workflow_dispatch branch dev "" true
plan_refuses "replace_files with notes_for" "replace_files" workflow_dispatch branch dev v0.2.0 true
plan_refuses "notes_for is no version" "is not a version" workflow_dispatch branch dev '$(id)' false
plan_refuses "notes_for has two lines" "is not a version" workflow_dispatch branch dev $'v0.2.0\nmode=release' false
plan_refuses "another event" "Unexpected event" push branch dev
plan_refuses "a release on a branch" "Unexpected event" release branch dev
echo "releases?per_page" > "$hub/fail"
plan_refuses "the releases can't be read" "Can't read the releases" workflow_dispatch tag v0.2.1 "" false

# ----------------------------------------------------------------------------------------------------------------------

if [ -e pwned ] || [ -e "$work/pwned" ]; then
	bad "a text was run as a command"
fi
echo "$passed passed, $failed failed."
[ "$failed" -eq 0 ]
