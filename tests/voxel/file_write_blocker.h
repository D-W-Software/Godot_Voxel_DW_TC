#ifndef VOXEL_TESTS_FILE_WRITE_BLOCKER_H
#define VOXEL_TESTS_FILE_WRITE_BLOCKER_H

#include "../../util/godot/core/string.h"
#include <cstdint>
#include <string>

namespace zylann::voxel::tests {

// While this exists, the operating system refuses writes to a part of a file, like it does when the disk is full: the
// error comes when buffered data is really written.
// - On Windows, that part is locked by another handle, so it can't be read either. The file is created if it does not
//   exist.
// - Elsewhere, files of the process can't be written from the beginning of that part on, and the size is not used.
class FileWriteBlocker {
public:
	static constexpr uint64_t TO_END = uint64_t(1) << 40;

	FileWriteBlocker(const String &path, const uint64_t begin, const uint64_t size = TO_END);
	~FileWriteBlocker();

private:
#ifdef _WIN32
	void *_handle = nullptr;
#else
	uint64_t _previous_limit = 0;
	void (*_previous_signal_handler)(int) = nullptr;
#endif
};

// While this exists, an existing file can't be opened for reading, and optionally not for writing either
class FileOpenBlocker {
public:
	FileOpenBlocker(const String &path, const bool allow_writing);
	~FileOpenBlocker();

	// False if the user may open every file, whatever its permissions are. That can only happen on Linux.
	static bool is_supported();

private:
#ifdef _WIN32
	void *_handle = nullptr;
#else
	std::string _path;
#endif
};

// Gives an existing file a second name. Returns false if the file system does not support it.
bool create_hard_link(const String &existing_path, const String &link_path);

} // namespace zylann::voxel::tests

#endif // VOXEL_TESTS_FILE_WRITE_BLOCKER_H
