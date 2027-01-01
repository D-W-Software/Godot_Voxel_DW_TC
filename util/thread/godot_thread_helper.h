#ifndef ZN_GODOT_THREAD_HELPER_H
#define ZN_GODOT_THREAD_HELPER_H

#ifndef ZN_GODOT_EXTENSION
#error "This class is exclusive to Godot Extension"
#endif

#include "../errors.h"
#include "../thread/thread.h"
#include <godot_cpp/classes/object.hpp>
#include <godot_cpp/core/class_db.hpp>

#include <atomic>

namespace zylann {

// Proxy-object to run a C-style callback using GDExtension threads.
// This class isn't intented to be exposed.
//
// It is recommended to use Godot threads instead of vanilla std::thread,
// because Godot sets up additional stuff in `Thread` (like script debugging and platform-specific stuff to set
// priority). To use Godot threads in GDExtension, you are FORCED to send an object method as callback. And to do that,
// the object must be registered.
class ZN_GodotThreadHelper : public ::godot::Object {
	GDCLASS(ZN_GodotThreadHelper, ::godot::Object)
public:
	ZN_GodotThreadHelper() {}

	void set_callback(Thread::Callback callback, void *data) {
		_callback = callback;
		_callback_data = data;
		_was_run = false;
	}

	bool has_callback() const {
		return _callback != nullptr;
	}

	// Tells if the callback was called since it was set
	bool was_run() const {
		return _was_run;
	}

	void run();

private:
	static void _bind_methods();

	Thread::Callback _callback = nullptr;
	void *_callback_data = nullptr;
	std::atomic_bool _was_run = { false };
};

} // namespace zylann

#endif // ZN_GODOT_THREAD_HELPER_H
