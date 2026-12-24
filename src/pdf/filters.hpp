#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "pdf/object.hpp"

namespace ag::pdf {

struct StreamFilterError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Applies the stream's /Filter chain. When `stop_at_image_codec` is true,
// DCTDecode/JPXDecode/CCITTFaxDecode/JBIG2Decode are left for the image decoder
// and reported through `image_codec`.
std::vector<std::uint8_t> decode_stream(const Stream& stream, bool stop_at_image_codec = false,
                                        std::string* image_codec = nullptr);

// Applies the filter chain to arbitrary bytes, used for xref/font streams and
// tests.
std::vector<std::uint8_t> decode_bytes(const std::vector<std::uint8_t>& raw, const Object* filter,
                                       const Object* parms, bool stop_at_image_codec = false,
                                       std::string* image_codec = nullptr);

// Reduces a filter or parms entry array to the indexed element.
const Object* filter_item(const Object* value, std::size_t index);

}  // namespace ag::pdf
