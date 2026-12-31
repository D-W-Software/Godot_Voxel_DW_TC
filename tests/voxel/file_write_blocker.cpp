#include "file_write_blocker.h"
#include "../../util/testing/test_macros.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <signal.h>
#include <sys/resource.h>
#endif

namespace zylann::voxel::tests {

#ifdef _WIN32

FileWriteBlocker::FileWriteBlocker(
		const String &path,
		const uint64_t begin,
		const uint64_t size,
		const bool deny_reading
) {
	const DWORD share_mode = FILE_SHARE_WRITE | FILE_SHARE_DELETE | (deny_reading ? 0 : FILE_SHARE_READ);
	const Char16String path_utf16 = path.utf16();
	_handle = CreateFileW(
			reinterpret_cast<LPCWSTR>(path_utf16.get_data()),
			GENERIC_READ | GENERIC_WRITE,
			share_mode,
			nullptr,
			OPEN_ALWAYS,
			FILE_ATTRIBUTE_NORMAL,
			nullptr
	);
	ZN_TEST_ASSERT(_handle != INVALID_HANDLE_VALUE);
	OVERLAPPED position = {};
	position.Offset = static_cast<DWORD>(begin & 0xffffffff);
	position.OffsetHigh = static_cast<DWORD>(begin >> 32);
	const DWORD size_low = static_cast<DWORD>(size & 0xffffffff);
	const DWORD size_high = static_cast<DWORD>(size >> 32);
	const DWORD flags = LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY;
	ZN_TEST_ASSERT(LockFileEx(_handle, flags, 0, size_low, size_high, &position));
}

FileWriteBlocker::~FileWriteBlocker() {
	// This also unlocks the file
	CloseHandle(_handle);
}

#else

FileWriteBlocker::FileWriteBlocker(
		const String &path,
		const uint64_t begin,
		const uint64_t size,
		const bool deny_reading
) {
	rlimit limit;
	ZN_TEST_ASSERT(getrlimit(RLIMIT_FSIZE, &limit) == 0);
	_previous_limit = limit.rlim_cur;
	// Otherwise the process would end
	_previous_signal_handler = signal(SIGXFSZ, SIG_IGN);
	limit.rlim_cur = begin;
	ZN_TEST_ASSERT(setrlimit(RLIMIT_FSIZE, &limit) == 0);
}

FileWriteBlocker::~FileWriteBlocker() {
	rlimit limit;
	ZN_TEST_ASSERT(getrlimit(RLIMIT_FSIZE, &limit) == 0);
	limit.rlim_cur = _previous_limit;
	ZN_TEST_ASSERT(setrlimit(RLIMIT_FSIZE, &limit) == 0);
	signal(SIGXFSZ, _previous_signal_handler);
}

#endif

} // namespace zylann::voxel::tests
