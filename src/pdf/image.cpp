#include "pdf/image.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "pdf/colorspace.hpp"
#include "pdf/filters.hpp"
#include "pdf/jpeg.hpp"

namespace ag::pdf {
namespace {

struct BitReader {
    const std::vector<std::uint8_t>& bytes;
    std::size_t bit = 0;

    std::uint32_t read(int count) {
        std::uint32_t value = 0;
        for (int i = 0; i < count; ++i) {
            const std::size_t index = bit >> 3;
            const bool set = index < bytes.size() && ((bytes[index] >> (7 - (bit & 7))) & 1U) != 0;
            value = (value << 1) | (set ? 1U : 0U);
            ++bit;
        }
        return value;
    }
};

}  // namespace

bool decode_image(const File& file, const Stream& stream, ImageData& out, std::string* error) {
    out = {};
    auto fail = [&](std::string message) {
        if (error != nullptr) *error = std::move(message);
        return false;
    };
    const Dict& dict = stream.dict;

    auto resolved_entry = [&](const char* key) -> Object {
        const Object* entry = dict.find(key);
        return entry != nullptr ? file.resolve(*entry) : Object::null();
    };
    const Object filter = resolved_entry("Filter");
    Object parms = resolved_entry("DecodeParms");
    if (parms.is_null()) parms = resolved_entry("DP");

    std::string codec;
    std::vector<std::uint8_t> bytes;
    try {
        bytes = decode_bytes(stream.raw, filter.is_null() ? nullptr : &filter, parms.is_null() ? nullptr : &parms, true,
                             &codec);
    } catch (const std::exception& ex) {
        return fail(std::string("image filter failed: ") + ex.what());
    }
    if (codec == "DCTDecode" || codec == "DCT") {
        if (!decode_jpeg(bytes, out, error)) return false;
        const Object smask_obj = resolved_entry("SMask");
        if (const Stream* smask = smask_obj.as_stream(); smask != nullptr) {
            ImageData mask;
            if (decode_image(file, *smask, mask, nullptr) && mask.width == out.width && mask.height == out.height) {
                out.opaque = false;
                for (std::size_t i = 0; i < out.rgba.size(); i += 4) out.rgba[i + 3] = mask.rgba[i + 3];
            }
        }
        return true;
    }
    if (!codec.empty()) return fail("unsupported image codec: " + codec);

    const int width = dict_int(dict, "Width", 0);
    const int height = dict_int(dict, "Height", 0);
    if (width <= 0 || height <= 0 || width > 65536 || height > 65536) {
        return fail("invalid image dimensions");
    }
    const int bpc = dict_int(dict, "BitsPerComponent", 8);
    const bool image_mask = dict_bool(dict, "ImageMask", false);
    const Object decode = resolved_entry("Decode");
    const Array* decode_array = decode.as_array();

    if (image_mask) {
        if (bpc != 1 && bpc != 8) return fail("unsupported imagemask depth");
        const std::size_t row_bytes = (static_cast<std::size_t>(width) * static_cast<std::size_t>(bpc) + 7) / 8;
        if (bytes.size() < row_bytes * static_cast<std::size_t>(height)) return fail("truncated imagemask data");
        out.width = width;
        out.height = height;
        out.opaque = false;
        out.rgba.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 0);
        float d0 = 0.0F;
        float d1 = 1.0F;
        if (decode_array != nullptr && decode_array->size() >= 2) {
            d0 = static_cast<float>(file.resolve((*decode_array)[0]).as_number());
            d1 = static_cast<float>(file.resolve((*decode_array)[1]).as_number());
        }
        for (int y = 0; y < height; ++y) {
            BitReader reader{bytes, static_cast<std::size_t>(y) * row_bytes * 8};
            for (int x = 0; x < width; ++x) {
                const int sample = static_cast<int>(reader.read(bpc));
                const float normalized =
                    bpc == 1 ? (sample == 0 ? 0.0F : 1.0F) : static_cast<float>(sample) / 255.0F;
                const float mapped = d0 + normalized * (d1 - d0);
                const std::uint8_t alpha =
                    static_cast<std::uint8_t>(std::lround(std::clamp(1.0F - mapped, 0.0F, 1.0F) * 255.0F));
                out.rgba[(static_cast<std::size_t>(y) * width + x) * 4 + 3] = alpha;
            }
        }
        return true;
    }

    const Object cs_obj = resolved_entry("ColorSpace");
    if (cs_obj.is_null()) return fail("image missing ColorSpace");
    const std::shared_ptr<ColorSpace> cs = ColorSpace::from_object(file, cs_obj);
    if (!cs) return fail("invalid image ColorSpace");
    if (bpc != 1 && bpc != 2 && bpc != 4 && bpc != 8) return fail("unsupported image bit depth");

    const int components = std::max(1, cs->components());
    const std::size_t row_bytes =
        (static_cast<std::size_t>(width) * static_cast<std::size_t>(components) * static_cast<std::size_t>(bpc) + 7) / 8;
    if (bytes.size() < row_bytes * static_cast<std::size_t>(height)) return fail("truncated image data");

    out.width = width;
    out.height = height;
    out.rgba.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 0);
    const int max_value = (1 << bpc) - 1;
    const bool has_decode = decode_array != nullptr &&
                            decode_array->size() >= static_cast<std::size_t>(components * 2);
    if (bpc == 8 && !has_decode &&
        (cs->kind() == ColorSpace::Kind::Rgb || cs->kind() == ColorSpace::Kind::Gray) &&
        components == (cs->kind() == ColorSpace::Kind::Rgb ? 3 : 1)) {
        const int channels = components;
        const std::size_t row_size = static_cast<std::size_t>(width) * static_cast<std::size_t>(channels);
        for (int y = 0; y < height; ++y) {
            const std::uint8_t* src = bytes.data() + static_cast<std::size_t>(y) * row_size;
            std::uint8_t* dst = out.rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4;
            if (channels == 3) {
                for (int x = 0; x < width; ++x) {
                    dst[0] = src[0];
                    dst[1] = src[1];
                    dst[2] = src[2];
                    dst[3] = 255;
                    src += 3;
                    dst += 4;
                }
            } else {
                for (int x = 0; x < width; ++x) {
                    const std::uint8_t v = src[x];
                    dst[0] = v;
                    dst[1] = v;
                    dst[2] = v;
                    dst[3] = 255;
                    dst += 4;
                }
            }
        }
        const Object smask_obj = resolved_entry("SMask");
        if (const Stream* smask = smask_obj.as_stream(); smask != nullptr) {
            ImageData mask;
            if (decode_image(file, *smask, mask, nullptr) && mask.width == width && mask.height == height) {
                out.opaque = false;
                for (std::size_t i = 0; i < out.rgba.size(); i += 4) out.rgba[i + 3] = mask.rgba[i];
            }
        }
        return true;
    }
    float decode_min[8] = {};
    float decode_max[8] = {};
    if (has_decode) {
        for (int c = 0; c < components && c < 8; ++c) {
            decode_min[c] = static_cast<float>(file.resolve((*decode_array)[static_cast<std::size_t>(c * 2)]).as_number());
            decode_max[c] =
                static_cast<float>(file.resolve((*decode_array)[static_cast<std::size_t>(c * 2 + 1)]).as_number());
        }
    }

    for (int y = 0; y < height; ++y) {
        BitReader reader{bytes, static_cast<std::size_t>(y) * row_bytes * 8};
        for (int x = 0; x < width; ++x) {
            float values[8] = {};
            if (cs->kind() == ColorSpace::Kind::Indexed) {
                const float sample = static_cast<float>(reader.read(bpc));
                const float mapped = has_decode ? decode_min[0] + (sample / static_cast<float>(max_value)) *
                                                                     (decode_max[0] - decode_min[0])
                                                : sample;
                values[0] = mapped;
            } else {
                for (int c = 0; c < components && c < 8; ++c) {
                    const float sample = static_cast<float>(reader.read(bpc));
                    const float normalized = sample / static_cast<float>(max_value);
                    values[c] = has_decode ? decode_min[c] + normalized * (decode_max[c] - decode_min[c]) : normalized;
                }
            }
            const Color color = cs->to_rgb(values);
            std::uint8_t* dst = out.rgba.data() + (static_cast<std::size_t>(y) * width + x) * 4;
            dst[0] = static_cast<std::uint8_t>(std::lround(std::clamp(color.r, 0.0F, 1.0F) * 255.0F));
            dst[1] = static_cast<std::uint8_t>(std::lround(std::clamp(color.g, 0.0F, 1.0F) * 255.0F));
            dst[2] = static_cast<std::uint8_t>(std::lround(std::clamp(color.b, 0.0F, 1.0F) * 255.0F));
            dst[3] = 255;
        }
    }

    const Object smask_obj = resolved_entry("SMask");
    if (const Stream* smask = smask_obj.as_stream(); smask != nullptr) {
        ImageData mask;
        if (decode_image(file, *smask, mask, nullptr) && mask.width == width && mask.height == height) {
            out.opaque = false;
            for (std::size_t i = 0; i < out.rgba.size(); i += 4) out.rgba[i + 3] = mask.rgba[i];
        }
    }
    return true;
}

}  // namespace ag::pdf
