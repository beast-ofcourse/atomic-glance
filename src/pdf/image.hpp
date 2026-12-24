#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "pdf/file.hpp"
#include "pdf/object.hpp"

namespace ag::pdf {

struct ImageData {
    int width = 0;
    int height = 0;
    // RGBA8, row-major, non-premultiplied.
    std::vector<std::uint8_t> rgba;
    bool opaque = true;

    bool empty() const { return width <= 0 || height <= 0 || rgba.empty(); }
};

bool decode_image(const File& file, const Stream& stream, ImageData& out, std::string* error = nullptr);

}  // namespace ag::pdf
