#ifndef VOXEL_TESTS_FILE_WRITE_BLOCKER_H
#define VOXEL_TESTS_FILE_WRITE_BLOCKER_H

#include "../../util/godot/core/string.h"
#include <cstdint>

namespace zylann::voxel::tests {

// While this exists, the operating system refuses writes to a part of a file, like it does when the disk is full: the
// error comes when buffered data is really written.
// - On Windows, that part is locked by another handle, so it can't be read either. The file is created if it does not
//   exist.
// - Elsewhere, files of the process can't be written from the beginning of that part on, and the size is not used.
class FileWriteBlocker {
public:
	static constexpr uint64_t TO_END = uint64_t(1) << 40;

	// With `deny_reading`, the file can't be opened for reading either on Windows
	FileWriteBlocker(
			const String &path,
			const uint64_t begin,
			const uint64_t size = TO_END,
			const bool deny_reading = false
	);
	~FileWriteBlocker();

private:
#ifdef _WIN32
	void *_handle = nullptr;
#else
	uint64_t _previous_limit = 0;
	void (*_previous_signal_handler)(int) = nullptr;
#endif
};

} // namespace zylann::voxel::tests

#endif // VOXEL_TESTS_FILE_WRITE_BLOCKER_H
