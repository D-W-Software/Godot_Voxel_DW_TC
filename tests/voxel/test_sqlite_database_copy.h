#ifndef VOXEL_TESTS_SQLITE_DATABASE_COPY_H
#define VOXEL_TESTS_SQLITE_DATABASE_COPY_H

namespace zylann::voxel::tests {

void test_sqlite_database_copy_cached_blocks();
void test_sqlite_database_copy_between_saves();
void test_sqlite_database_copy_while_loads_wait();
void test_sqlite_database_copy_invalid_paths();
void test_sqlite_database_copy_to_itself();
void test_sqlite_database_copy_of_missing_database();
void test_sqlite_database_copy_while_locked();
void test_sqlite_database_copy_to_full_disk();
void test_sqlite_database_copy_with_io_errors();
void test_sqlite_database_copy_failed_replacement();
void test_sqlite_database_copy_beside_files_of_earlier_copy();
void test_sqlite_database_copy_of_write_ahead_log();
void test_sqlite_database_copy_while_another_connection_writes();
void test_sqlite_database_copy_after_changing_path();
void test_sqlite_database_copy_after_releasing_stream();
void test_sqlite_database_copy_twice_at_once();
void test_sqlite_database_copy_during_another_copy();
void test_sqlite_database_copy_task_never_run();

} // namespace zylann::voxel::tests

#endif // VOXEL_TESTS_SQLITE_DATABASE_COPY_H
