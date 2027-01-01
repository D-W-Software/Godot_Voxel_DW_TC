#include "file_functions.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>
#else
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#endif

namespace zylann {

#ifdef _WIN32

namespace {

std::wstring to_wide_string(const char *utf8) {
	// The length includes the final zero
	const int length = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
	if (length <= 0) {
		return std::wstring();
	}
	std::wstring wide(length, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &wide[0], length);
	wide.resize(length - 1);
	return wide;
}

enum FileIdResult { //
	FILE_ID_FOUND,
	FILE_ID_NO_FILE,
	FILE_ID_ERROR
};

FileIdResult get_file_id(const char *path, BY_HANDLE_FILE_INFORMATION &out_info) {
	// Asks for no access, so this works while others use the file. The last flag is needed for directories.
	const HANDLE handle = CreateFileW(
			to_wide_string(path).c_str(),
			0,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr,
			OPEN_EXISTING,
			FILE_FLAG_BACKUP_SEMANTICS,
			nullptr
	);
	if (handle == INVALID_HANDLE_VALUE) {
		const DWORD error = GetLastError();
		return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? FILE_ID_NO_FILE : FILE_ID_ERROR;
	}
	const bool success = GetFileInformationByHandle(handle, &out_info) != 0;
	CloseHandle(handle);
	return success ? FILE_ID_FOUND : FILE_ID_ERROR;
}

} // namespace

FileComparison compare_files(const char *path_a, const char *path_b) {
	BY_HANDLE_FILE_INFORMATION a;
	BY_HANDLE_FILE_INFORMATION b;
	const FileIdResult result_a = get_file_id(path_a, a);
	const FileIdResult result_b = get_file_id(path_b, b);
	if (result_a == FILE_ID_NO_FILE || result_b == FILE_ID_NO_FILE) {
		return FILE_COMPARISON_DIFFERENT;
	}
	if (result_a == FILE_ID_ERROR || result_b == FILE_ID_ERROR) {
		return FILE_COMPARISON_UNKNOWN;
	}
	const bool same = a.dwVolumeSerialNumber == b.dwVolumeSerialNumber && a.nFileIndexHigh == b.nFileIndexHigh &&
			a.nFileIndexLow == b.nFileIndexLow;
	return same ? FILE_COMPARISON_SAME : FILE_COMPARISON_DIFFERENT;
}

bool rename_or_replace_file(const char *from_path, const char *to_path) {
	const std::wstring from = to_wide_string(from_path);
	const std::wstring to = to_wide_string(to_path);
	// Programs like virus scanners open new files for a moment, and they can't be renamed meanwhile. SQLite does the
	// same when it deletes files.
	const unsigned int max_attempts = 10;
	for (unsigned int i = 0; i < max_attempts; ++i) {
		if (i > 0) {
			Sleep(25);
		}
		if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0) {
			return true;
		}
		const DWORD error = GetLastError();
		if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION) {
			return false;
		}
	}
	return false;
}

#else

FileComparison compare_files(const char *path_a, const char *path_b) {
	const char *paths[2] = { path_a, path_b };
	struct stat infos[2];
	bool unknown = false;
	for (unsigned int i = 0; i < 2; ++i) {
		if (stat(paths[i], &infos[i]) != 0) {
			if (errno == ENOENT || errno == ENOTDIR) {
				return FILE_COMPARISON_DIFFERENT;
			}
			unknown = true;
		}
	}
	if (unknown) {
		return FILE_COMPARISON_UNKNOWN;
	}
	const bool same = infos[0].st_dev == infos[1].st_dev && infos[0].st_ino == infos[1].st_ino;
	return same ? FILE_COMPARISON_SAME : FILE_COMPARISON_DIFFERENT;
}

bool rename_or_replace_file(const char *from_path, const char *to_path) {
	return rename(from_path, to_path) == 0;
}

#endif

} // namespace zylann
