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
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace zylann::voxel::tests {

#ifdef _WIN32

FileWriteBlocker::FileWriteBlocker(const String &path, const uint64_t begin, const uint64_t size) {
	const DWORD share_mode = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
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

FileOpenBlocker::FileOpenBlocker(const String &path, const bool allow_writing) {
	const Char16String path_utf16 = path.utf16();
	_handle = CreateFileW(
			reinterpret_cast<LPCWSTR>(path_utf16.get_data()),
			GENERIC_READ,
			allow_writing ? FILE_SHARE_WRITE : 0,
			nullptr,
			OPEN_EXISTING,
			FILE_ATTRIBUTE_NORMAL,
			nullptr
	);
	ZN_TEST_ASSERT(_handle != INVALID_HANDLE_VALUE);
}

FileOpenBlocker::~FileOpenBlocker() {
	CloseHandle(_handle);
}

bool FileOpenBlocker::is_supported() {
	return true;
}

bool create_hard_link(const String &existing_path, const String &link_path) {
	const Char16String existing_utf16 = existing_path.utf16();
	const Char16String link_utf16 = link_path.utf16();
	return CreateHardLinkW(
				   reinterpret_cast<LPCWSTR>(link_utf16.get_data()),
				   reinterpret_cast<LPCWSTR>(existing_utf16.get_data()),
				   nullptr
		   ) != 0;
}

#else

FileWriteBlocker::FileWriteBlocker(const String & /* path */, const uint64_t begin, const uint64_t /* size */) {
	// This also applies to log files of the engine. Lines that it prints meanwhile can be missing there.
	rlimit limit;
	ZN_TEST_ASSERT(getrlimit(RLIMIT_FSIZE, &limit) == 0);
	_previous_limit = limit.rlim_cur;
	// Otherwise the process would end
	_previous_signal_handler = signal(SIGXFSZ, SIG_IGN);
	ZN_TEST_ASSERT(_previous_signal_handler != SIG_ERR);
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

FileOpenBlocker::FileOpenBlocker(const String &path, const bool allow_writing) : _path(path.utf8().get_data()) {
	ZN_TEST_ASSERT(chmod(_path.c_str(), allow_writing ? S_IWUSR : 0) == 0);
}

FileOpenBlocker::~FileOpenBlocker() {
	chmod(_path.c_str(), S_IRUSR | S_IWUSR);
}

bool FileOpenBlocker::is_supported() {
	return geteuid() != 0;
}

bool create_hard_link(const String &existing_path, const String &link_path) {
	return link(existing_path.utf8().get_data(), link_path.utf8().get_data()) == 0;
}

#endif

} // namespace zylann::voxel::tests
