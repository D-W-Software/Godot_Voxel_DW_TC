#ifndef ZN_TEST_MACROS_H
#define ZN_TEST_MACROS_H

#include "../errors.h"
#include "../string/std_string.h"

#if defined(ZN_GODOT) || defined(ZN_GODOT_EXTENSION)
#include "../godot/core/string.h"
#endif

// Fork patch: for `ZN_TEST_ASSERT_MSG`, which can have any of these types of messages.
// Both texts are printed as one, because Godot only prints the second one if there are two.
namespace zylann::testing {

inline void print_failed_check(const char *error, const StdString &msg, const char *func, const char *file, int line) {
	print_error((StdString(error) + msg).c_str(), func, file, line);
}

inline void print_failed_check(const char *error, const char *msg, const char *func, const char *file, int line) {
	print_failed_check(error, StdString(msg), func, file, line);
}

#if defined(ZN_GODOT) || defined(ZN_GODOT_EXTENSION)
inline void print_failed_check(const char *error, const String &msg, const char *func, const char *file, int line) {
	print_failed_check(error, zylann::godot::to_std_string(msg), func, file, line);
}
#endif

} // namespace zylann::testing

// TODO These should actually make the test return and only then fail. This is to allow things like test directories to
// be cleaned up

#define ZN_TEST_ASSERT(m_cond)                                                                                         \
	if ((m_cond) == false) {                                                                                           \
		zylann::print_error("FATAL: Condition \"" #m_cond "\" is false.", __FUNCTION__, __FILE__, __LINE__);           \
		ZN_GENERATE_TRAP();                                                                                            \
	}

#define ZN_TEST_ASSERT_V(m_cond, m_retval)                                                                             \
	if ((m_cond) == false) {                                                                                           \
		zylann::print_error("FATAL: Condition \"" #m_cond "\" is false.", __FUNCTION__, __FILE__, __LINE__);           \
		ZN_GENERATE_TRAP();                                                                                            \
	}

#define ZN_TEST_ASSERT_MSG(m_cond, m_msg)                                                                              \
	if ((m_cond) == false) {                                                                                           \
		zylann::testing::print_failed_check(                                                                           \
				"FATAL: Condition \"" #m_cond "\" is false. ", m_msg, __FUNCTION__, __FILE__, __LINE__                 \
		);                                                                                                             \
		ZN_GENERATE_TRAP();                                                                                            \
	}

#endif // ZN_TEST_MACROS_H
