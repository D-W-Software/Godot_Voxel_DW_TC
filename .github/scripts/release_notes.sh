#!/usr/bin/env bash
# Puts the notes of a version from RELEASE_NOTES.md in the text of its release. Only reads files and prints, it never
# changes a release: release_page.sh does. Fork addition, see "Releases" in FORK.md.
#
# Usage:
#   release_notes.sh list <notes file>
#     Prints the versions in the file, one per line.
#   release_notes.sh show <version, like v0.2.1> <notes file> [<file with the text of the release>]
#     Prints the text with the notes of the version, between two markers that GitHub does not show. If the text has them
#     already, only what is between them is replaced. If not, the notes are added at the end. The rest stays the same,
#     byte for byte.
#   release_notes.sh has <file with the text of the release>
#     Prints "yes" if the text has notes, "no" if not.
#
# Fails, and prints only an error, if the version has no right part in the file or the markers in the text are broken.
set -uo pipefail
# Bytes instead of characters, so nothing in a text can be invalid
export LC_ALL=C

start_marker='<!-- release-notes:start -->'
end_marker='<!-- release-notes:end -->'
required='### What Projects Must Change'
# GitHub allows 125000 characters. Counted in bytes here, so this can only be too strict.
max_length=125000

die() {
	echo "::error::$*" >&2
	exit 1
}
check_file() {
	[ -r "$1" ] || die "release_notes.sh can't read $1."
}

# Prints the version of each part, or with `version` only the text of that part. Checks the headings in both cases.
# "## " in code blocks is no heading. Works with mawk and gawk.
read_notes() { # <file> [version]
	required="$required" version="${2-}" awk '
		function fail(text) { print "::error::" FILENAME ": " text > "/dev/stderr"; failed = 1; exit 1 }
		function end_of_part() {
			if (code) fail("code below \"## " part "\" does not end.")
			if (part == "" || part != ENVIRON["version"]) return
			if (required_count != 1)
				fail("\"## " part "\" needs one part \"" ENVIRON["required"] "\", but has " required_count + 0 ".")
			if (!required_text) fail("\"" ENVIRON["required"] "\" of \"## " part "\" is empty.")
		}
		{
			sub(/\r$/, "")
			text = $0
			sub(/^ ? ? ?/, "", text)
			in_code = code
			first = substr(text, 1, 1)
			if (first == "`" || first == "~") {
				count = 1
				while (substr(text, count + 1, 1) == first) count++
				rest = substr(text, count + 1)
				if (!code && count >= 3 && !(first == "`" && index(rest, "`"))) {
					code = count
					code_character = first
					in_code = 1
				} else if (code && first == code_character && count >= code && rest ~ /^[ \t]*$/) {
					code = 0
				}
			}
			heading = ""
			if (!in_code && text ~ /^#+[ \t]/) {
				heading = text
				sub(/[ \t]+$/, "", heading)
			}
		}
		heading ~ /^##[ \t]/ {
			end_of_part()
			part = heading
			sub(/^##[ \t]+/, "", part)
			if (part !~ /^v[0-9]+\.[0-9]+\.[0-9]+$/) fail("the heading \"" heading "\" is not a version like \"## v1.2.3\".")
			if (part in seen) fail("\"" heading "\" is there twice.")
			seen[part] = 1
			below_required = 0
			if (ENVIRON["version"] == "") print part
			next
		}
		part != "" && part == ENVIRON["version"] {
			if (heading == ENVIRON["required"]) { required_count++; below_required = 1 }
			else if (heading ~ /^###?[ \t]/) below_required = 0
			else if (below_required && $0 !~ /^[ \t]*$/) required_text = 1
			# Without empty lines at the start and the end
			if ($0 ~ /^[ \t]*$/) { if (printed) empty = empty "\n"; next }
			printf "%s%s\n", empty, $0
			empty = ""
			printed = 1
		}
		END {
			if (failed) exit 1
			end_of_part()
			if (failed) exit 1
			if (ENVIRON["version"] != "" && !(ENVIRON["version"] in seen))
				fail("has no part \"## " ENVIRON["version"] "\".")
		}' "$1"
}

# Sets start_line and end_line, to 0 if the text has no markers
find_markers() { # <file>
	local starts ends
	# Whole lines, also with Windows line endings
	starts="$(tr -d '\r' < "$1" | grep -nxF -- "$start_marker" | cut -d : -f 1)"
	ends="$(tr -d '\r' < "$1" | grep -nxF -- "$end_marker" | cut -d : -f 1)"
	# Anywhere, also twice in one line
	local all
	all="$(grep -oF -e "$start_marker" -e "$end_marker" -- "$1" | wc -l)"
	start_line=0
	end_line=0
	[ "$all" -ne 0 ] || return 0
	if ! [[ "$all" -eq 2 && "$starts" =~ ^[0-9]+$ && "$ends" =~ ^[0-9]+$ ]] || [ "$starts" -ge "$ends" ]; then
		die "In the text of the release, the markers of the notes are broken. There must be one line" \
			"\"$start_marker\" and below it one line \"$end_marker\", or none of them. Correct the text on GitHub."
	fi
	start_line="$starts"
	end_line="$ends"
}

case "${1-} $#" in
	"list 2")
		check_file "$2"
		versions="$(read_notes "$2")" || exit 1
		[ -n "$versions" ] || die "$2 has no versions."
		printf '%s\n' "$versions"
		;;
	"has 2")
		check_file "$2"
		find_markers "$2"
		if [ "$start_line" -gt 0 ]; then echo "yes"; else echo "no"; fi
		;;
	"show 3" | "show 4")
		version="$2"
		[[ "$version" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || die "\"$version\" is not a version like v1.2.3."
		work="$(mktemp -d)" || exit 1
		trap 'rm -rf "$work"' EXIT
		# Copies, because they are read more than once
		check_file "$3"
		cat -- "$3" > "$work/notes.md" || die "release_notes.sh can't read $3."
		: > "$work/text"
		if [ $# -eq 4 ]; then
			check_file "$4"
			cat -- "$4" > "$work/text" || die "release_notes.sh can't read $4."
		fi

		(cd "$work" && read_notes notes.md "$version") > "$work/part" || exit 1
		if grep -qF -e "$start_marker" -e "$end_marker" "$work/part"; then
			die "The part of $version contains a marker (\"$start_marker\" or \"$end_marker\")."
		fi
		find_markers "$work/text"
		{
			if [ "$start_line" -gt 0 ]; then
				head -n "$((start_line - 1))" "$work/text"
			elif [ -s "$work/text" ]; then
				cat "$work/text"
				# An empty line before the notes. `$(...)` is empty if the last character is a newline.
				[ -z "$(tail -c 1 "$work/text")" ] || echo
				echo
			fi
			printf '%s\n' "$start_marker"
			cat "$work/part"
			printf '%s\n' "$end_marker"
			if [ "$end_line" -gt 0 ]; then
				tail -n "+$((end_line + 1))" "$work/text"
			fi
		} > "$work/result" || die "Can't write the new text."
		length="$(wc -c < "$work/result")"
		[ "$length" -le "$max_length" ] ||
			die "The text of the release would be too long: $((length)) bytes, at most $max_length are allowed."
		cat "$work/result"
		;;
	*)
		echo "Usage: release_notes.sh list <notes> | show <version> <notes> [<text>] | has <text>" >&2
		exit 2
		;;
esac
