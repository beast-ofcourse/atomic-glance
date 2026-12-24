#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "pdf/image.hpp"

namespace ag::pdf {

// Decodes baseline/extended sequential JPEG (SOF0/SOF1) entropy-coded streams.
bool decode_jpeg(const std::vector<std::uint8_t>& data, ImageData& out, std::string* error = nullptr);

}  // namespace ag::pdf
