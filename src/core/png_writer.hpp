#pragma once

#include <cstdint>
#include <string>

namespace ag {

// Encodes tightly packed RGBA8 pixels as an 8-bit RGB PNG.
bool write_png(const std::string& path, int width, int height, const std::uint8_t* rgba, std::string& error);

}  // namespace ag
