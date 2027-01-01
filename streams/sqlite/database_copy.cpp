#include "database_copy.h"
#include "../../thirdparty/sqlite/sqlite3.h"
#include "../../util/containers/std_vector.h"
#include "../../util/io/file_functions.h"
#include "../../util/io/log.h"
#include "../../util/profiling.h"
#include "../../util/string/format.h"
#include "connection.h"
#include <cstdint>
#include <string_view>

namespace zylann::voxel::sqlite {

namespace {

// Files SQLite creates beside a database while it is in use. It finds them by their name.
constexpr const char *JOURNAL_SUFFIX = "-journal";
constexpr const char *WAL_SUFFIX = "-wal";
constexpr const char *SHARED_MEMORY_SUFFIX = "-shm";

bool ends_with_ignoring_case(const std::string_view s, const std::string_view lowercase_suffix) {
	if (s.size() < lowercase_suffix.size()) {
		return false;
	}
	const std::string_view end = s.substr(s.size() - lowercase_suffix.size());
	for (size_t i = 0; i < end.size(); ++i) {
		const char c = end[i] >= 'A' && end[i] <= 'Z' ? static_cast<char>(end[i] - 'A' + 'a') : end[i];
		if (c != lowercase_suffix[i]) {
			return false;
		}
	}
	return true;
}

// If the program that used an earlier copy did not close it properly, changes can be left in these files. SQLite would
// apply them to whatever database has that name, so they would damage the new copy. They can't be deleted, because the
// earlier copy may need them, and has to stay valid if copying fails.
bool check_no_files_of_earlier_copy(const StdString &target_path) {
	for (const char *suffix : { JOURNAL_SUFFIX, WAL_SUFFIX }) {
		const StdString path = target_path + suffix;
		if (database_file_exists(path)) {
			ZN_PRINT_ERROR(format(
					"Could not copy the database, \"{}\" exists. An earlier copy is in use or was not closed. Open "
					"and close it, or delete both files.",
					path
			));
			return false;
		}
	}
	return true;
}

// The name can't be used by another copy to the same target, also not by one of another process, or by one that was
// left by a crash.
StdString get_temporary_path(const StdString &target_path) {
	uint64_t number;
	sqlite3_randomness(sizeof(number), &number);
	StdString path = target_path;
	path += '.';
	for (unsigned int i = 0; i < 16; ++i) {
		path += "0123456789abcdef"[(number >> (4 * i)) & 0xf];
	}
	path += ".tmp";
	return path;
}

} // namespace

bool database_file_exists(const StdString &path) {
	sqlite3_vfs *vfs = sqlite3_vfs_find(nullptr);
	int exists = 0;
	// Files without data don't count
	const int rc = vfs->xAccess(vfs, path.c_str(), SQLITE_ACCESS_EXISTS, &exists);
	return rc != SQLITE_OK || exists != 0;
}

StdString get_full_database_path(const StdString &path) {
	sqlite3_vfs *vfs = sqlite3_vfs_find(nullptr);
	StdVector<char> buffer;
	buffer.resize(vfs->mxPathname + 1, '\0');
	const int rc = vfs->xFullPathname(vfs, path.c_str(), static_cast<int>(buffer.size()), buffer.data());
	if (rc != SQLITE_OK && rc != SQLITE_OK_SYMLINK) {
		return StdString();
	}
	return StdString(buffer.data());
}

bool check_copy_target(const StdString &database_path, const StdString &target_path) {
	for (const char *suffix : { "", JOURNAL_SUFFIX, WAL_SUFFIX, SHARED_MEMORY_SUFFIX }) {
		if (!ends_with_ignoring_case(target_path, suffix)) {
			continue;
		}
		const StdString path = target_path.substr(0, target_path.size() - std::string_view(suffix).size());
		if (path == database_path || compare_files(path.c_str(), database_path.c_str()) != FILE_COMPARISON_DIFFERENT) {
			ZN_PRINT_ERROR(format(
					"Could not copy the database, the target \"{}\" is the database itself, or a file that belongs "
					"to it.",
					target_path
			));
			return false;
		}
	}
	return true;
}

bool copy_database(Connection &connection, const StdString &target_path) {
	ZN_PROFILE_SCOPE();

	const char *database_path = connection.get_file_path();
	if (database_path == nullptr || database_path[0] == '\0') {
		ZN_PRINT_ERROR("Could not copy the database, it is not a file.");
		return false;
	}
	if (!check_copy_target(database_path, target_path) || !check_no_files_of_earlier_copy(target_path)) {
		return false;
	}

	const StdString temporary_path = get_temporary_path(target_path);

	bool success = connection.copy_to_new_file(temporary_path.c_str());

	// Check again, because copying can take long
	success = success && check_no_files_of_earlier_copy(target_path);

	if (success && !rename_or_replace_file(temporary_path.c_str(), target_path.c_str())) {
		ZN_PRINT_ERROR(
				format("Could not copy the database, \"{}\" can't be replaced. Maybe it is in use.", target_path)
		);
		success = false;
	}

	if (!success) {
		// SQLite's function tries again for a moment if another program has the file open
		sqlite3_vfs *vfs = sqlite3_vfs_find(nullptr);
		const int rc = vfs->xDelete(vfs, temporary_path.c_str(), 0);
		if (rc != SQLITE_OK && rc != SQLITE_IOERR_DELETE_NOENT) {
			ZN_PRINT_ERROR(format("Could not delete the temporary file \"{}\"", temporary_path));
		}
	}

	return success;
}

} // namespace zylann::voxel::sqlite
