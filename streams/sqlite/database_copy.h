#ifndef VOXEL_STREAM_SQLITE_DATABASE_COPY_H
#define VOXEL_STREAM_SQLITE_DATABASE_COPY_H

#include "../../util/string/std_string.h"

namespace zylann::voxel::sqlite {

class Connection;

// Tells if a file exists that has data. Also true if that can't be found out.
bool database_file_exists(const StdString &path);

// Returns an absolute path, or an empty string if there is an error. Where the system has links, the ones in the path
// are followed, like SQLite does when it opens a database.
StdString get_full_database_path(const StdString &path);

// Checks if a copy of a database can be written to the target. Prints an error and returns false if the target is the
// database itself, even if it is written differently, or one of the files SQLite may create beside it.
bool check_copy_target(const StdString &database_path, const StdString &target_path);

// Copies all that is committed in the database of the connection, as it is at one moment, even if others write into it
// meanwhile. The target is only replaced when the copy is complete. If this returns false, an error was printed, the
// target is unchanged, and can be tried again. No transaction must be active on the connection.
bool copy_database(Connection &connection, const StdString &target_path);

} // namespace zylann::voxel::sqlite

#endif // VOXEL_STREAM_SQLITE_DATABASE_COPY_H
