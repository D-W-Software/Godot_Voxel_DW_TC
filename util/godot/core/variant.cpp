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

bool decode_variant(Span<const uint8_t> src, Variant &dst, size_t &out_read_size) {
	VariantDecoder decoder(src);
	return decoder.decode(0, dst, out_read_size);
}

bool VariantDecoder::decode(const size_t pos, Variant &dst, size_t &out_read_size) {
	const bool objects_allowed = false;

	ZN_ASSERT_RETURN_V_MSG(
			pos <= _src.size() && _src.size() - pos >= sizeof(uint32_t),
			false,
			"Failed to deserialize Variant: not enough data"
	);

#if defined(ZN_GODOT)
	int read_length;
	const Error err = decode_variant(dst, _src.data() + pos, _src.size() - pos, &read_length, objects_allowed);
	ZN_ASSERT_RETURN_V_MSG(err == OK, false, "Failed to deserialize Variant");
	out_read_size = read_length;
	return true;

#elif defined(ZN_GODOT_EXTENSION)
	// TODO Optimization: this is a waste. Godot would have to expose support for reading directly from a raw buffer.
	// but that likely won't happen soon given how niche that is
	if (_bytes.is_empty()) {
		_bytes.resize(_src.size());
		uint8_t *pba_data = _bytes.ptrw();
		ZN_ASSERT_RETURN_V(pba_data != nullptr, false);
		memcpy(pba_data, _src.data(), _src.size());
	}

	// TODO Optimization: getting size first and then reading the variant is actually twice as slow as it could be.
	// Internally, Godot deserializes the entire Variant, **throws it away**, then return the size.
	// Then we deserialize the Variant, which Godot returns us, without the size it actually computes again.
	// https://github.com/godotengine/godot/blob/b729a56c899680fdc5093270d727c5c8f31479a9/core/variant/variant_call.cpp#L945
	// This waste could be avoided if Godot could simply return both, but since this API has to conform with
	// data types compatibles with scripts, it sounds hard to avoid wasted cycles here...
	const int64_t size_read = _bytes.decode_var_size(pos, objects_allowed);
	// Fork: the size is 0 if there was an error
	ZN_ASSERT_RETURN_V_MSG(size_read > 0, false, "Failed to deserialize Variant");
	dst = _bytes.decode_var(pos, objects_allowed);

	out_read_size = size_read;
	return true;
#endif
}

} // namespace zylann::godot
