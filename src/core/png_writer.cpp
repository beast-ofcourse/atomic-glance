#include "core/png_writer.hpp"

#include <zlib.h>

#include <cstring>
#include <fstream>
#include <vector>

namespace ag {
namespace {

void append_be32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 24));
    out.push_back(static_cast<std::uint8_t>(value >> 16));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
}

void append_chunk(std::vector<std::uint8_t>& out, const char type[4], const std::uint8_t* data,
                  std::size_t size) {
    append_be32(out, static_cast<std::uint32_t>(size));
    const std::size_t type_offset = out.size();
    out.insert(out.end(), type, type + 4);
    if (size > 0) out.insert(out.end(), data, data + size);
    const uLong crc = crc32(0L, out.data() + type_offset, static_cast<uInt>(size + 4));
    append_be32(out, static_cast<std::uint32_t>(crc));
}

}  // namespace

bool write_png(const std::string& path, int width, int height, const std::uint8_t* rgba, std::string& error) {
    error.clear();
    if (width <= 0 || height <= 0 || rgba == nullptr) {
        error = "invalid image dimensions";
        return false;
    }
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 3 + 1;
    std::vector<std::uint8_t> raw(row_bytes * static_cast<std::size_t>(height));
    for (int y = 0; y < height; ++y) {
        std::uint8_t* dst = raw.data() + static_cast<std::size_t>(y) * row_bytes;
        const std::uint8_t* src = rgba + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4;
        dst[0] = 0;
        for (int x = 0; x < width; ++x) {
            dst[1 + x * 3 + 0] = src[x * 4 + 0];
            dst[1 + x * 3 + 1] = src[x * 4 + 1];
            dst[1 + x * 3 + 2] = src[x * 4 + 2];
        }
    }
    uLongf compressed_size = compressBound(static_cast<uLong>(raw.size()));
    std::vector<std::uint8_t> compressed(compressed_size);
    if (compress2(compressed.data(), &compressed_size, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) {
        error = "zlib compression failed";
        return false;
    }
    compressed.resize(compressed_size);

    std::vector<std::uint8_t> png;
    png.reserve(compressed.size() + 64);
    static constexpr std::uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    png.insert(png.end(), kSignature, kSignature + 8);

    std::vector<std::uint8_t> ihdr;
    append_be32(ihdr, static_cast<std::uint32_t>(width));
    append_be32(ihdr, static_cast<std::uint32_t>(height));
    ihdr.push_back(8);
    ihdr.push_back(2);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    append_chunk(png, "IHDR", ihdr.data(), ihdr.size());
    append_chunk(png, "IDAT", compressed.data(), compressed.size());
    append_chunk(png, "IEND", nullptr, 0);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        error = "unable to write " + path;
        return false;
    }
    file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    if (!file) {
        error = "failed writing " + path;
        return false;
    }
    return true;
}

}  // namespace ag
