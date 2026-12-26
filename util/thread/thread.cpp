#include "thread.h"
#include "../godot/classes/os.h"
#include "../memory/memory.h"

#if defined(ZN_GODOT)
#include <core/os/thread.h>
#elif defined(ZN_GODOT_EXTENSION)
#include "godot_thread_helper.h"
#include <godot_cpp/classes/thread.hpp>
#include <godot_cpp/variant/callable_method_pointer.hpp>
#ifdef VOXEL_TESTS
#include <godot_cpp/variant/callable_custom.hpp>
#endif
// using namespace godot;
#endif

#include <thread>

namespace zylann {

#ifdef VOXEL_TESTS

namespace {
unsigned int g_testing_start_failures = 0;

bool testing_take_start_failure() {
	if (g_testing_start_failures == 0) {
		return false;
	}
	--g_testing_start_failures;
	return true;
}
} // namespace

void Thread::testing_fail_next_starts(unsigned int count) {
	g_testing_start_failures = count;
}

#endif

#if defined(ZN_GODOT)

struct ThreadImpl {
	::Thread thread;
#ifdef VOXEL_TESTS
	bool testing_start_failed = false;
#endif
};

Thread::Thread() {
	_impl = ZN_NEW(ThreadImpl);
}

Thread::~Thread() {
	ZN_DELETE(_impl);
}

void Thread::start(Callback p_callback, void *p_userdata, Priority priority) {
#ifdef VOXEL_TESTS
	_impl->testing_start_failed = testing_take_start_failure();
	if (_impl->testing_start_failed) {
		return;
	}
#endif
	::Thread::Settings settings;
	settings.priority = ::Thread::Priority(priority);
	_impl->thread.start(p_callback, p_userdata, settings);
}

bool Thread::is_started() const {
	return _impl->thread.is_started();
}

void Thread::wait_to_finish() {
	_impl->thread.wait_to_finish();
}

bool Thread::has_failed_to_start() const {
	// The engine calls the callback directly, there is nothing that can fail once the thread exists.
#ifdef VOXEL_TESTS
	return _impl->testing_start_failed;
#else
	return false;
#endif
}

void Thread::set_name(const char *name) {
	::Thread::set_name(String(name));
}

#elif defined(ZN_GODOT_EXTENSION)

#ifdef VOXEL_TESTS

// Makes Godot fail to call the function of a thread, after the thread was created.
class TestingFailingCallable : public ::godot::CallableCustom {
public:
	uint32_t hash() const override {
		return 0;
	}
	::godot::String get_as_text() const override {
		return "testing_failed_start";
	}
	CompareEqualFunc get_compare_equal_func() const override {
		return [](const CallableCustom *a, const CallableCustom *b) { return a == b; };
	}
	CompareLessFunc get_compare_less_func() const override {
		return [](const CallableCustom *a, const CallableCustom *b) { return a < b; };
	}
	bool is_valid() const override {
		return true;
	}
	::godot::ObjectID get_object() const override {
		return ::godot::ObjectID();
	}
	void call(
			const ::godot::Variant **p_arguments,
			int p_argcount,
			::godot::Variant &r_return_value,
			GDExtensionCallError &r_call_error
	) const override {
		r_call_error.error = GDEXTENSION_CALL_ERROR_INVALID_METHOD;
	}
};

#endif

struct ThreadImpl {
	::godot::Ref<::godot::Thread> thread;
	ZN_GodotThreadHelper *helper;

	ThreadImpl() {
		thread.instantiate();
		helper = memnew(ZN_GodotThreadHelper);
	}

	~ThreadImpl() {
		memdelete(helper);
	}
};

Thread::Thread() {
	_impl = ZN_NEW(ThreadImpl);
}

Thread::~Thread() {
	ZN_DELETE(_impl);
}

void Thread::start(Callback p_callback, void *p_userdata, Priority priority) {
	::godot::Thread::Priority gd_priority = ::godot::Thread::Priority(priority);
	_impl->helper->set_callback(p_callback, p_userdata);

	// Fork: don't use `Callable(object, method_name)`. Godot would then look up the method in `ClassDB` from the new
	// thread. The main thread may be registering extension classes at that time, which Godot 4.7 does without taking
	// the lock that readers of `ClassDB` use, so the method was sometimes not found and the thread stopped right away.
	// A method pointer needs no lookup.
	::godot::Callable callable = callable_mp(_impl->helper, &ZN_GodotThreadHelper::run);
#ifdef VOXEL_TESTS
	if (testing_take_start_failure()) {
		callable = ::godot::Callable(memnew(TestingFailingCallable));
	}
#endif
	_impl->thread->start(callable, gd_priority);
}

bool Thread::is_started() const {
	return _impl->thread->is_started();
}

void Thread::wait_to_finish() {
	_impl->thread->wait_to_finish();
}

bool Thread::has_failed_to_start() const {
	// Order matters: `is_alive` becomes false after the callback returned, so if the callback did run, we see it.
	return _impl->helper->has_callback() && !_impl->thread->is_alive() && !_impl->helper->was_run();
}

void Thread::set_name(const char *name) {
	// TODO GDExtension is not exposing a way to set the name of the current thread.
}

#endif

void Thread::sleep_usec(uint32_t microseconds) {
	OS::get_singleton()->delay_usec(microseconds);
}

unsigned int Thread::get_hardware_concurrency() {
	return std::thread::hardware_concurrency();
}

namespace {

uint64_t get_hash(const std::thread::id &p_t) {
	static std::hash<std::thread::id> hasher;
	// TODO Maybe not a good idea to use a hash, could have collisions?
	return hasher(p_t);
}

} // namespace

Thread::ID Thread::get_caller_id() {
	static thread_local ID caller_id = get_hash(std::this_thread::get_id());
	return caller_id;
}

} // namespace zylann
