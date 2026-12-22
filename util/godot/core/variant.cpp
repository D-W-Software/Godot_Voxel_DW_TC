#include "variant.h"

#if defined(ZN_GODOT)
#include <core/io/marshalls.h>
#elif defined(ZN_GODOT_EXTENSION)
#include <godot_cpp/variant/utility_functions.hpp>
#endif

namespace zylann::godot {

size_t get_variant_encoded_size(const Variant &src) {
#if defined(ZN_GODOT)
	int len;
	const Error err = encode_variant(src, nullptr, len, false);
	ZN_ASSERT_RETURN_V_MSG(err == OK, 0, "Error when trying to encode Variant metadata.");
	return len;
#elif defined(ZN_GODOT_EXTENSION)
	// TODO Optimization: this is a waste. Godot would have to expose support for getting the size up-front.
	// but that likely won't happen soon given how niche that is
	::godot::PackedByteArray dst = ::godot::UtilityFunctions::var_to_bytes(src);
	return dst.size();
#endif
}

size_t encode_variant(const Variant &src, Span<uint8_t> dst) {
#if defined(ZN_GODOT)
	int written_length;
	const Error err = encode_variant(src, dst.data(), written_length, false);
	ZN_ASSERT_RETURN_V(err == OK, 0);
	return written_length;

#elif defined(ZN_GODOT_EXTENSION)
	// TODO Optimization: this is a waste. Godot would have to expose support for writing directly to a raw buffer.
	// but that likely won't happen soon given how niche that is
	::godot::PackedByteArray pba = ::godot::UtilityFunctions::var_to_bytes(src);

	const size_t written_length = pba.size();
	ZN_ASSERT_RETURN_V(written_length <= dst.size(), 0);

	const uint8_t *pba_data = pba.ptr();
	ZN_ASSERT_RETURN_V(pba_data != nullptr, 0);

	memcpy(dst.data(), pba_data, written_length);

	return pba.size();
#endif
}

#if defined(ZN_GODOT_EXTENSION)

namespace {

// Checks if the Variant at the beginning of `src` occupies exactly `size` bytes, given that `src` can be decoded and
// `encoded` is the result of encoding the decoded value again. Sizes can differ when `src` was written with another
// floating-point precision, even if that is only the case of a value nested in a container.
bool is_encoded_variant_size(Span<const uint8_t> src, const ::godot::PackedByteArray &encoded) {
	const size_t size = encoded.size();
	if (size == 0 || size > src.size()) {
		return false;
	}
	if (memcmp(src.data(), encoded.ptr(), size) == 0) {
		return true;
	}

	// The same size can still have different contents, for example objects are encoded as an ID which changes every
	// time. So decode an array of two elements: the `size` bytes to check, followed by a known integer. The integer is
	// only found if the first element ends where we expect.
	const uint32_t int64_header = static_cast<uint32_t>(Variant::INT) | (1 << 16);
	const int64_t end_marker = 0x5a4e5f454e445f31;

	::godot::PackedByteArray pba;
	pba.resize(2 * sizeof(uint32_t) + size + sizeof(uint32_t) + sizeof(uint64_t));
	pba.encode_u32(0, Variant::ARRAY);
	pba.encode_u32(sizeof(uint32_t), 2);
	memcpy(pba.ptrw() + 2 * sizeof(uint32_t), src.data(), size);
	pba.encode_u32(2 * sizeof(uint32_t) + size, int64_header);
	pba.encode_s64(3 * sizeof(uint32_t) + size, end_marker);

	const Variant decoded = ::godot::UtilityFunctions::bytes_to_var(pba);
	if (decoded.get_type() != Variant::ARRAY) {
		return false;
	}
	const ::godot::Array array = decoded;
	return array.size() == 2 && array[1].get_type() == Variant::INT && static_cast<int64_t>(array[1]) == end_marker;
}

} // namespace

#endif

bool decode_variant(Span<const uint8_t> src, Variant &dst, size_t &out_read_size) {
#if defined(ZN_GODOT)
	int read_length;
	const Error err = decode_variant(dst, src.data(), src.size(), &read_length, false);
	ZN_ASSERT_RETURN_V_MSG(err == OK, false, "Failed to deserialize Variant");
	out_read_size = read_length;
	return true;

#elif defined(ZN_GODOT_EXTENSION)
	// TODO Optimization: this is a waste. Godot would have to expose support for reading directly from a raw buffer.
	// but that likely won't happen soon given how niche that is
	ZN_ASSERT_RETURN_V_MSG(src.size() >= sizeof(uint32_t), false, "Failed to deserialize Variant: not enough data");
	::godot::PackedByteArray pba;
	pba.resize(src.size());
	uint8_t *pba_data = pba.ptrw();
	ZN_ASSERT_RETURN_V(pba_data != nullptr, false);
	memcpy(pba_data, src.data(), src.size());
	dst = ::godot::UtilityFunctions::bytes_to_var(pba);
	// Fork: Godot doesn't tell how many bytes were read, and `src` can contain more data after the Variant. So get the
	// size by encoding the result again.
	// It doesn't return errors either, only a null Variant. The type is in the first byte of the header.
	ZN_ASSERT_RETURN_V_MSG(
			dst.get_type() != Variant::NIL || src[0] == Variant::NIL, false, "Failed to deserialize Variant"
	);
	const ::godot::PackedByteArray encoded = ::godot::UtilityFunctions::var_to_bytes(dst);
	ZN_ASSERT_RETURN_V_MSG(
			is_encoded_variant_size(src, encoded),
			false,
			"Failed to deserialize Variant: can't tell its size. It may have been saved with a different "
			"floating-point "
			"precision."
	);
	out_read_size = encoded.size();
	return true;
#endif
}

} // namespace zylann::godot
