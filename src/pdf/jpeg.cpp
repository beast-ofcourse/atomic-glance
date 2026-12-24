#include "pdf/jpeg.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace ag::pdf {
namespace {

constexpr std::uint8_t kZigzag[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

struct BitReader;

struct HuffmanTable {
    std::array<int, 17> counts{};
    std::array<std::uint8_t, 256> symbols{};
    bool valid = false;

    int decode(class BitReader& bits) const;
};

struct BitReader {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;
    std::uint32_t buffer = 0;
    int available = 0;
    bool exhausted = false;

    int read_bit() {
        if (available == 0) {
            if (pos >= size) {
                exhausted = true;
                return 0;
            }
            std::uint8_t byte = data[pos++];
            if (byte == 0xFF) {
                if (pos >= size || data[pos] == 0x00) {
                    if (pos < size) ++pos;
                } else {
                    // A marker terminates entropy-coded data; return zero bits.
                    --pos;
                    exhausted = true;
                    return 0;
                }
            }
            buffer = byte;
            available = 8;
        }
        --available;
        return static_cast<int>((buffer >> available) & 1U);
    }

    int read_bits(int count) {
        int value = 0;
        for (int i = 0; i < count; ++i) value = (value << 1) | read_bit();
        return value;
    }

    void align() {
        available = 0;
        buffer = 0;
        if (pos > 0 && data[pos - 1] == 0xFF) --pos;
    }
};

int HuffmanTable::decode(BitReader& bits) const {
    int code = 0;
    int index = 0;
    for (int length = 1; length <= 16; ++length) {
        code = (code << 1) | bits.read_bit();
        const int first = index;
        const int count = counts[static_cast<std::size_t>(length)];
        if (code - first < count) return symbols[static_cast<std::size_t>(index + code - first)];
        index += count;
    }
    return -1;
}

struct Component {
    int id = 0;
    int h = 1;
    int v = 1;
    int quant = 0;
    int dc_table = 0;
    int ac_table = 0;
    int dc_predictor = 0;
    std::vector<std::uint8_t> plane;
    int plane_width = 0;
    int plane_height = 0;
};

std::uint16_t read_be16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

int receive_extend(BitReader& bits, int count) {
    if (count == 0) return 0;
    const int value = bits.read_bits(count);
    const int threshold = 1 << (count - 1);
    return value < threshold ? value - ((1 << count) - 1) : value;
}

void inverse_dct(const float* coeff, std::uint8_t* block) {
    float temp[64];
    for (int row = 0; row < 8; ++row) {
        for (int x = 0; x < 8; ++x) {
            float sum = 0.0F;
            for (int u = 0; u < 8; ++u) {
                sum += coeff[row * 8 + u] * std::cos((2.0 * row + 1.0) * u * 3.14159265358979323846 / 16.0) *
                       (u == 0 ? 0.7071067811865476 : 1.0);
            }
            temp[row * 8 + x] = sum * 0.5F;
        }
    }
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            float sum = 0.0F;
            for (int v = 0; v < 8; ++v) {
                sum += temp[v * 8 + x] * std::cos((2.0 * y + 1.0) * v * 3.14159265358979323846 / 16.0) *
                       (v == 0 ? 0.7071067811865476 : 1.0);
            }
            const float value = sum * 0.5F + 128.0F;
            block[y * 8 + x] = static_cast<std::uint8_t>(std::clamp(value + 0.5F, 0.0F, 255.0F));
        }
    }
}

}  // namespace

bool decode_jpeg(const std::vector<std::uint8_t>& data, ImageData& out, std::string* error) {
    auto fail = [&](const char* message) {
        if (error != nullptr) *error = message;
        return false;
    };
    if (data.size() < 4 || data[0] != 0xFF || data[1] != 0xD8) return fail("JPEG: missing SOI");

    std::array<std::array<float, 64>, 4> quant{};
    std::array<HuffmanTable, 4> dc_tables;
    std::array<HuffmanTable, 4> ac_tables;
    std::vector<Component> components;
    int width = 0, height = 0, max_h = 0, max_v = 0, restart_interval = 0;
    int adobe_transform = -1;
    bool jfif = false;
    bool has_sos = false;

    std::size_t pos = 2;
    while (pos + 1 < data.size()) {
        if (data[pos] != 0xFF) return fail("JPEG: expected marker");
        while (pos < data.size() && data[pos] == 0xFF) ++pos;
        if (pos >= data.size()) break;
        const std::uint8_t marker = data[pos++];
        if (marker == 0xD9 || marker == 0xDA) {
            if (marker == 0xD9) break;
            if (pos + 1 >= data.size()) return fail("JPEG: truncated SOS");
            const std::size_t length = read_be16(data.data() + pos);
            if (length < 6 || pos + length > data.size()) return fail("JPEG: invalid SOS length");
            const int count = data[pos + 2];
            if (count <= 0 || count > 4 || pos + 3 + count * 2 + 3 > pos + length) return fail("JPEG: invalid SOS components");
            for (int i = 0; i < count; ++i) {
                const int id = data[pos + 3 + i * 2];
                const int tables = data[pos + 4 + i * 2];
                for (Component& comp : components) {
                    if (comp.id == id) {
                        comp.dc_table = tables >> 4;
                        comp.ac_table = tables & 15;
                    }
                }
            }
            if (data[pos + 3 + count * 2] != 0 || data[pos + 4 + count * 2] != 63 ||
                data[pos + 5 + count * 2] != 0) {
                return fail("JPEG: unsupported progressive or spectral selection");
            }
            has_sos = true;
            pos += length;
            break;
        }
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue;
        if (pos + 2 > data.size()) return fail("JPEG: truncated marker");
        const std::size_t length = read_be16(data.data() + pos);
        if (length < 2 || pos + length > data.size()) return fail("JPEG: invalid segment length");
        const std::uint8_t* seg = data.data() + pos + 2;
        const std::size_t seg_len = length - 2;
        pos += length;

        if (marker == 0xDB) {  // DQT
            std::size_t at = 0;
            while (at < seg_len) {
                const int info = seg[at++];
                const int precision = info >> 4;
                const int id = info & 15;
                if (id >= 4 || (precision != 0 && precision != 1) || at + (precision ? 128 : 64) > seg_len) {
                    return fail("JPEG: invalid DQT");
                }
                for (int k = 0; k < 64; ++k) {
                    const int value = precision ? read_be16(seg + at + k * 2) : seg[at + k];
                    quant[static_cast<std::size_t>(id)][kZigzag[k]] = static_cast<float>(std::max(1, value));
                }
                at += precision ? 128 : 64;
            }
        } else if (marker == 0xC4) {  // DHT
            std::size_t at = 0;
            while (at < seg_len) {
                if (at + 17 > seg_len) return fail("JPEG: truncated DHT");
                const int info = seg[at++];
                const int table_class = info >> 4;
                const int id = info & 15;
                if (table_class > 1 || id >= 4) return fail("JPEG: invalid DHT id");
                HuffmanTable& table = table_class == 0 ? dc_tables[static_cast<std::size_t>(id)]
                                                       : ac_tables[static_cast<std::size_t>(id)];
                table = {};
                int total = 0;
                for (int len = 1; len <= 16; ++len) {
                    table.counts[static_cast<std::size_t>(len)] = seg[at++];
                    total += table.counts[static_cast<std::size_t>(len)];
                }
                if (total > 256 || at + total > seg_len) return fail("JPEG: invalid DHT counts");
                std::memcpy(table.symbols.data(), seg + at, static_cast<std::size_t>(total));
                at += static_cast<std::size_t>(total);
                table.valid = true;
            }
        } else if (marker == 0xC0 || marker == 0xC1) {  // SOF0 / SOF1
            if (seg_len < 6 || seg[0] != 8) return fail("JPEG: unsupported precision");
            height = read_be16(seg + 1);
            width = read_be16(seg + 3);
            const int count = seg[5];
            if (width <= 0 || height <= 0 || width > 65536 || height > 65536 || count < 1 || count > 4 ||
                seg_len < static_cast<std::size_t>(6 + count * 3)) {
                return fail("JPEG: invalid frame header");
            }
            components.clear();
            max_h = max_v = 0;
            for (int i = 0; i < count; ++i) {
                Component comp;
                comp.id = seg[6 + i * 3];
                const int factors = seg[7 + i * 3];
                comp.h = factors >> 4;
                comp.v = factors & 15;
                comp.quant = seg[8 + i * 3];
                if (comp.h < 1 || comp.h > 4 || comp.v < 1 || comp.v > 4 || comp.quant >= 4) {
                    return fail("JPEG: invalid component sampling");
                }
                max_h = std::max(max_h, comp.h);
                max_v = std::max(max_v, comp.v);
                components.push_back(comp);
            }
        } else if (marker == 0xDD) {  // DRI
            if (seg_len < 2) return fail("JPEG: invalid DRI");
            restart_interval = read_be16(seg);
        } else if (marker == 0xE0 && seg_len >= 5 && std::memcmp(seg, "JFIF", 4) == 0) {
            jfif = true;
        } else if (marker == 0xEE && seg_len >= 12 && std::memcmp(seg, "Adobe", 5) == 0) {
            adobe_transform = seg[11];
        }
    }
    if (!has_sos || width <= 0 || height <= 0 || components.empty()) return fail("JPEG: missing SOS or SOF");

    const int mcus_x = (width + max_h * 8 - 1) / (max_h * 8);
    const int mcus_y = (height + max_v * 8 - 1) / (max_v * 8);
    for (Component& comp : components) {
        comp.plane_width = mcus_x * comp.h * 8;
        comp.plane_height = mcus_y * comp.v * 8;
        const std::size_t plane_size = static_cast<std::size_t>(comp.plane_width) *
                                       static_cast<std::size_t>(comp.plane_height);
        if (plane_size > (64U << 20)) return fail("JPEG: component plane too large");
        comp.plane.assign(plane_size, 128);
    }

    BitReader bits{data.data() + pos, data.size() - pos, 0, 0, 0, false};
    int mcu_index = 0;
    for (int my = 0; my < mcus_y; ++my) {
        for (int mx = 0; mx < mcus_x; ++mx) {
            if (restart_interval > 0 && mcu_index > 0 && mcu_index % restart_interval == 0) {
                bits.align();
                while (bits.pos + 1 < bits.size && bits.data[bits.pos] == 0xFF &&
                       bits.data[bits.pos + 1] >= 0xD0 && bits.data[bits.pos + 1] <= 0xD7) {
                    bits.pos += 2;
                }
                for (Component& comp : components) comp.dc_predictor = 0;
            }
            for (Component& comp : components) {
                const HuffmanTable& dc = dc_tables[static_cast<std::size_t>(comp.dc_table)];
                const HuffmanTable& ac = ac_tables[static_cast<std::size_t>(comp.ac_table)];
                if (!dc.valid || !ac.valid) return fail("JPEG: missing Huffman tables");
                for (int v = 0; v < comp.v; ++v) {
                    for (int h = 0; h < comp.h; ++h) {
                        const int dc_symbol = dc.decode(bits);
                        if (dc_symbol < 0) return fail("JPEG: corrupt DC Huffman code");
                        comp.dc_predictor += receive_extend(bits, dc_symbol);
                        const float* q = quant[static_cast<std::size_t>(comp.quant)].data();
                        float block[64] = {};
                        block[0] = static_cast<float>(comp.dc_predictor) * q[0] / 8.0F;
                        bool all_ac_zero = true;
                        for (int k = 1; k < 64;) {
                            const int symbol = ac.decode(bits);
                            if (symbol < 0) return fail("JPEG: corrupt AC Huffman code");
                            const int run = symbol >> 4;
                            const int size = symbol & 15;
                            if (size == 0) {
                                if (run == 15) k += 16;
                                else break;
                            } else {
                                k += run;
                                if (k >= 64) break;
                                block[kZigzag[static_cast<std::size_t>(k)]] =
                                    static_cast<float>(receive_extend(bits, size)) * q[kZigzag[static_cast<std::size_t>(k)]];
                                all_ac_zero = false;
                                ++k;
                            }
                        }
                        std::uint8_t pixels[64];
                        if (all_ac_zero) {
                            const std::uint8_t level = static_cast<std::uint8_t>(
                                std::clamp(block[0] + 128.0F + 0.5F, 0.0F, 255.0F));
                            std::memset(pixels, level, sizeof pixels);
                        } else {
                            inverse_dct(block, pixels);
                        }
                        const int bx = (mx * comp.h + h) * 8;
                        const int by = (my * comp.v + v) * 8;
                        for (int row = 0; row < 8; ++row) {
                            std::memcpy(comp.plane.data() + static_cast<std::size_t>(by + row) *
                                                                static_cast<std::size_t>(comp.plane_width) +
                                                                static_cast<std::size_t>(bx),
                                        pixels + row * 8, 8);
                        }
                    }
                }
            }
            ++mcu_index;
        }
    }

    auto sample = [&](const Component& comp, int x, int y) -> float {
        const int sx = x * comp.h / max_h;
        const int sy = y * comp.v / max_v;
        return static_cast<float>(comp.plane[static_cast<std::size_t>(std::min(sy, comp.plane_height - 1)) *
                                                 static_cast<std::size_t>(comp.plane_width) +
                                             static_cast<std::size_t>(std::min(sx, comp.plane_width - 1))]);
    };

    out = {};
    out.width = width;
    out.height = height;
    out.opaque = true;
    out.rgba.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 255);
    const bool ycbcr = components.size() == 3 && adobe_transform != 0 &&
                       (jfif || adobe_transform == 1 || adobe_transform == -1);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            float r = 0.0F, g = 0.0F, b = 0.0F;
            if (components.size() == 1) {
                r = g = b = sample(components[0], x, y);
            } else if (components.size() == 3) {
                const float c0 = sample(components[0], x, y);
                const float c1 = sample(components[1], x, y);
                const float c2 = sample(components[2], x, y);
                if (ycbcr) {
                    const float cr = c2 - 128.0F;
                    const float cb = c1 - 128.0F;
                    r = c0 + 1.402F * cr;
                    g = c0 - 0.344136F * cb - 0.714136F * cr;
                    b = c0 + 1.772F * cb;
                } else {
                    r = c0;
                    g = c1;
                    b = c2;
                }
            } else {
                const float k = 1.0F - sample(components[3], x, y) / 255.0F;
                r = (1.0F - sample(components[0], x, y) / 255.0F) * k * 255.0F;
                g = (1.0F - sample(components[1], x, y) / 255.0F) * k * 255.0F;
                b = (1.0F - sample(components[2], x, y) / 255.0F) * k * 255.0F;
            }
            std::uint8_t* px = out.rgba.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                                   static_cast<std::size_t>(x)) * 4;
            px[0] = static_cast<std::uint8_t>(std::clamp(r + 0.5F, 0.0F, 255.0F));
            px[1] = static_cast<std::uint8_t>(std::clamp(g + 0.5F, 0.0F, 255.0F));
            px[2] = static_cast<std::uint8_t>(std::clamp(b + 0.5F, 0.0F, 255.0F));
        }
    }
    return true;
}

}  // namespace ag::pdf
