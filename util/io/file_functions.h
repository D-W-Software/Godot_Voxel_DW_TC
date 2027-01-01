#ifndef ZN_FILE_FUNCTIONS_H
#define ZN_FILE_FUNCTIONS_H

namespace zylann {

// Fork patch: functions of the operating system that Godot does not have, or does not have in all versions we support.
// Paths are UTF-8, and can't have prefixes like `user://`.

enum FileComparison { //
	FILE_COMPARISON_DIFFERENT,
	FILE_COMPARISON_SAME,
	// Both exist, but the system does not tell which files they are
	FILE_COMPARISON_UNKNOWN
};

// Tells if two paths lead to the same file or directory, however they are written, also through links. They are
// different if one of them does not exist.
FileComparison compare_files(const char *path_a, const char *path_b);

// Renames a file in one step, and replaces the target if it exists. If this returns false, both files are unchanged.
// `DirAccess::rename` may remove the target before it renames, so nothing would be left if renaming fails.
bool rename_or_replace_file(const char *from_path, const char *to_path);

} // namespace zylann

#endif // ZN_FILE_FUNCTIONS_H
