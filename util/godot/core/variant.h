#ifndef ZN_GODOT_VARIANT_H
#define ZN_GODOT_VARIANT_H

#if defined(ZN_GODOT)
#include <core/variant/variant.h>
#elif defined(ZN_GODOT_EXTENSION)
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/variant.hpp>
using namespace godot;
#endif

#include "../../containers/span.h"

namespace zylann::godot {

size_t get_variant_encoded_size(const Variant &src);
size_t encode_variant(const Variant &src, Span<uint8_t> dst);
bool decode_variant(Span<const uint8_t> src, Variant &dst, size_t &out_read_size);

// Fork: decodes several values that are in the same data. With GDExtension, Godot only reads from a `PackedByteArray`.
// This copies the data once, while `decode_variant` has to copy everything after the value each time it is called.
class VariantDecoder {
public:
	// The data must stay valid and unchanged while this is used.
	VariantDecoder(Span<const uint8_t> src) : _src(src) {}

	bool decode(const size_t pos, Variant &dst, size_t &out_read_size);

private:
	Span<const uint8_t> _src;
#if defined(ZN_GODOT_EXTENSION)
	// Empty until the first value is decoded
	PackedByteArray _bytes;
#endif
};

} // namespace zylann::godot

#endif // ZN_GODOT_VARIANT_H
