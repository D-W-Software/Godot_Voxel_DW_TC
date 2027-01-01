#ifndef VOXEL_TESTS_SQLITE_FILE_SIMULATOR_H
#define VOXEL_TESTS_SQLITE_FILE_SIMULATOR_H

#ifdef VOXEL_ENABLE_SQLITE

#include "../../thirdparty/sqlite/sqlite3.h"
#include "../../util/godot/core/string.h"
#include "../../util/testing/test_macros.h"
#include <atomic>

namespace zylann::voxel::tests {

// While this exists, new SQLite connections use a file system that can be told to be full, or to refuse a lock.
// Connections must be closed before this is destroyed.
class SQLiteFileSimulator {
public:
	SQLiteFileSimulator() {
		s_base_vfs = sqlite3_vfs_find(nullptr);
		ZN_TEST_ASSERT(s_base_vfs != nullptr);
		s_is_full = false;
		s_refused_write_count = 0;
		s_locks_until_failure = -1;
		s_reads_until_failure = -1;
		s_writes_until_failure = -1;
		s_syncs_until_failure = -1;
		s_reads_until_callback = -1;
		s_page_reads_until_callback = -1;
		// Everything but opening files goes directly to the default one
		_vfs = *s_base_vfs;
		_vfs.pNext = nullptr;
		_vfs.zName = "voxel_test_full_disk";
		_vfs.szOsFile = sizeof(File) + s_base_vfs->szOsFile;
		_vfs.xOpen = open;
		ZN_TEST_ASSERT(sqlite3_vfs_register(&_vfs, 1) == SQLITE_OK);
	}

	~SQLiteFileSimulator() {
		sqlite3_vfs_unregister(&_vfs);
		ZN_TEST_ASSERT(sqlite3_vfs_register(s_base_vfs, 1) == SQLITE_OK);
	}

	void set_full(const bool full) {
		s_is_full = full;
	}

	unsigned int get_refused_write_count() const {
		return s_refused_write_count;
	}

	// Lets the given number of locks succeed, then one fails. Not with SQLITE_BUSY, because SQLite would try again
	// until the timeout of the connection.
	void fail_lock_after(const int succeeding_locks) {
		s_locks_until_failure = succeeding_locks;
	}

	// Lets the given number of reads succeed, then one fails
	void fail_read_after(const int succeeding_reads) {
		s_reads_until_failure = succeeding_reads;
	}

	// Tells if the read given to `fail_read_after` was requested. No read fails after this.
	bool stop_failing_reads() {
		return s_reads_until_failure.exchange(-1) < 0;
	}

	// Same for writes
	void fail_write_after(const int succeeding_writes) {
		s_writes_until_failure = succeeding_writes;
	}

	bool stop_failing_writes() {
		return s_writes_until_failure.exchange(-1) < 0;
	}

	// Same for making sure that written data is really on the disk
	void fail_sync_after(const int succeeding_syncs) {
		s_syncs_until_failure = succeeding_syncs;
	}

	bool stop_failing_syncs() {
		return s_syncs_until_failure.exchange(-1) < 0;
	}

	// Calls the function once before a connection starts reading, after it did that the given number of times. The
	// connection has no lock then, so the function can use the database with another one.
	void call_before_read(const int previous_reads, void (*callback)(void *), void *callback_data) {
		s_callback = callback;
		s_callback_data = callback_data;
		s_reads_until_callback = previous_reads;
	}

	// Calls the function once before something is read from a file, after that happened the given number of times. With
	// a write-ahead log, the function can use the database with another connection. What is being read won't change.
	void call_before_page_read(const int previous_reads, void (*callback)(void *), void *callback_data) {
		s_callback = callback;
		s_callback_data = callback_data;
		s_page_reads_until_callback = previous_reads;
	}

	// Tells if the function given to `call_before_read` or `call_before_page_read` was called. It won't be called after
	// this.
	bool stop_callback() {
		const int page_reads = s_page_reads_until_callback.exchange(-1);
		return s_reads_until_callback.exchange(-1) < 0 && page_reads < 0;
	}

	// Tells if the lock given to `fail_lock_after` was requested. No lock fails after this.
	bool stop_failing_locks() {
		return s_locks_until_failure.exchange(-1) < 0;
	}

private:
	// SQLite allocates the size told by `szOsFile`. The file of the default file system comes right after this.
	struct alignas(8) File {
		sqlite3_file base;
	};

	static sqlite3_file *get_base(sqlite3_file *file) {
		return reinterpret_cast<sqlite3_file *>(reinterpret_cast<File *>(file) + 1);
	}

	static int open(sqlite3_vfs *vfs, sqlite3_filename name, sqlite3_file *file, int flags, int *out_flags) {
		// Version 2 has shared memory, for write-ahead logs. It has no memory mapping, which is not used by default.
		static const sqlite3_io_methods s_methods = {
			2, // iVersion
			[](sqlite3_file *f) { return get_base(f)->pMethods->xClose(get_base(f)); },
			[](sqlite3_file *f, void *data, int size, sqlite3_int64 offset) {
				if (s_page_reads_until_callback >= 0 && s_page_reads_until_callback-- == 0) {
					s_callback(s_callback_data);
				}
				if (s_reads_until_failure >= 0 && s_reads_until_failure-- == 0) {
					return SQLITE_IOERR_READ;
				}
				return get_base(f)->pMethods->xRead(get_base(f), data, size, offset);
			},
			[](sqlite3_file *f, const void *data, int size, sqlite3_int64 offset) {
				if (s_is_full) {
					++s_refused_write_count;
					return SQLITE_FULL;
				}
				if (s_writes_until_failure >= 0 && s_writes_until_failure-- == 0) {
					return SQLITE_IOERR_WRITE;
				}
				return get_base(f)->pMethods->xWrite(get_base(f), data, size, offset);
			},
			[](sqlite3_file *f, sqlite3_int64 size) { return get_base(f)->pMethods->xTruncate(get_base(f), size); },
			[](sqlite3_file *f, int sync_flags) {
				if (s_syncs_until_failure >= 0 && s_syncs_until_failure-- == 0) {
					return SQLITE_IOERR_FSYNC;
				}
				return get_base(f)->pMethods->xSync(get_base(f), sync_flags);
			},
			[](sqlite3_file *f, sqlite3_int64 *size) { return get_base(f)->pMethods->xFileSize(get_base(f), size); },
			[](sqlite3_file *f, int lock) {
				if (lock == SQLITE_LOCK_SHARED && s_reads_until_callback >= 0 && s_reads_until_callback-- == 0) {
					s_callback(s_callback_data);
				}
				if (s_locks_until_failure >= 0 && s_locks_until_failure-- == 0) {
					return SQLITE_IOERR_LOCK;
				}
				return get_base(f)->pMethods->xLock(get_base(f), lock);
			},
			[](sqlite3_file *f, int lock) { return get_base(f)->pMethods->xUnlock(get_base(f), lock); },
			[](sqlite3_file *f, int *result) { return get_base(f)->pMethods->xCheckReservedLock(get_base(f), result); },
			[](sqlite3_file *f, int op, void *arg) {
				return get_base(f)->pMethods->xFileControl(get_base(f), op, arg);
			},
			[](sqlite3_file *f) { return get_base(f)->pMethods->xSectorSize(get_base(f)); },
			[](sqlite3_file *f) { return get_base(f)->pMethods->xDeviceCharacteristics(get_base(f)); },
			// Version 2
			[](sqlite3_file *f, int page, int page_size, int extend, void volatile **memory) {
				return get_base(f)->pMethods->xShmMap(get_base(f), page, page_size, extend, memory);
			},
			[](sqlite3_file *f, int offset, int count, int lock_flags) {
				return get_base(f)->pMethods->xShmLock(get_base(f), offset, count, lock_flags);
			},
			[](sqlite3_file *f) { get_base(f)->pMethods->xShmBarrier(get_base(f)); },
			[](sqlite3_file *f, int delete_flag) { return get_base(f)->pMethods->xShmUnmap(get_base(f), delete_flag); },
			// Version 3
			nullptr,
			nullptr
		};
		sqlite3_file *base_file = get_base(file);
		base_file->pMethods = nullptr;
		const int result = s_base_vfs->xOpen(s_base_vfs, name, base_file, flags, out_flags);
		// SQLite closes the file if it has methods, even if opening it failed
		file->pMethods = base_file->pMethods == nullptr ? nullptr : &s_methods;
		return result;
	}

	sqlite3_vfs _vfs;
	static inline sqlite3_vfs *s_base_vfs = nullptr;
	static inline std::atomic_bool s_is_full = { false };
	static inline std::atomic_uint32_t s_refused_write_count = { 0 };
	// Negative if no lock has to fail
	static inline std::atomic_int s_locks_until_failure = { -1 };
	// Negative if no read has to fail
	static inline std::atomic_int s_reads_until_failure = { -1 };
	// Negative if no write or sync has to fail
	static inline std::atomic_int s_writes_until_failure = { -1 };
	static inline std::atomic_int s_syncs_until_failure = { -1 };
	// Negative if nothing has to be called
	static inline std::atomic_int s_reads_until_callback = { -1 };
	static inline std::atomic_int s_page_reads_until_callback = { -1 };
	static inline void (*s_callback)(void *) = nullptr;
	static inline void *s_callback_data = nullptr;
};

// Holds a lock on the database, so other connections can't even read it. Those wait until their timeout.
class SQLiteExclusiveLock {
public:
	explicit SQLiteExclusiveLock(const String &database_path) {
		const StdString path = zylann::godot::to_std_string(database_path);
		ZN_TEST_ASSERT(sqlite3_open(path.c_str(), &_db) == SQLITE_OK);
		ZN_TEST_ASSERT(sqlite3_exec(_db, "BEGIN EXCLUSIVE", nullptr, nullptr, nullptr) == SQLITE_OK);
	}

	~SQLiteExclusiveLock() {
		ZN_TEST_ASSERT(sqlite3_exec(_db, "ROLLBACK", nullptr, nullptr, nullptr) == SQLITE_OK);
		sqlite3_close(_db);
	}

private:
	sqlite3 *_db = nullptr;
};

} // namespace zylann::voxel::tests

#endif // VOXEL_ENABLE_SQLITE

#endif // VOXEL_TESTS_SQLITE_FILE_SIMULATOR_H
