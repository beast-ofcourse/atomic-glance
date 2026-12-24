#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "pdf/file.hpp"
#include "pdf/raster.hpp"

namespace ag::pdf {

struct GlyphMask {
    int width = 0;
    int height = 0;
    int left = 0;
    int top = 0;
    std::vector<std::uint8_t> coverage;
};

class Font {
public:
    static std::shared_ptr<Font> load(const File& file, const Object& font_object);

    ~Font();
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    bool valid() const { return face_ != nullptr; }
    bool is_cid() const { return cid_; }
    bool is_bold() const;
    float ascent() const { return ascent_; }
    float descent() const { return descent_; }

    bool next_code(const std::string& bytes, std::size_t& pos, std::uint32_t& code) const;
    char32_t unicode(std::uint32_t code) const;
    float width(std::uint32_t code) const;
    bool get_glyph_path(std::uint32_t code, Path& out);
    // Rasterizes a glyph with FreeType into a device-space coverage mask.
    // Returns the integer device origin of the glyph baseline; the caller
    // draws the mask at (origin_x + left, origin_y - top).
    std::shared_ptr<const GlyphMask> rasterize_glyph(std::uint32_t code, const Matrix& glyph_to_device,
                                                     int& origin_x, int& origin_y);
    bool is_space_code(std::uint32_t code) const;

private:
    Font();

    void init_encoding(const std::string& encoding_name);
    void select_direct_charmap();
    void select_unicode_charmap();
    int glyph_index_for(std::uint32_t code) const;
    float freetype_width(std::uint32_t code) const;
    const Path& glyph_path_by_index(int glyph_index);
    char32_t map_encoding(std::uint32_t code) const;

    std::vector<std::uint8_t> font_bytes_;
    void* library_ = nullptr;
    void* face_ = nullptr;
    float scale_ = 1.0F;
    bool cid_ = false;
    bool symbolic_ = false;
    bool has_encoding_ = false;
    bool embedded_ = false;
    bool direct_charmap_ = false;
    int flags_ = 0;
    float ascent_ = 800.0F;
    float descent_ = -200.0F;

    int first_char_ = 0;
    int last_char_ = -1;
    std::vector<float> widths_;
    float missing_width_ = 0.0F;
    float default_width_ = 1000.0F;
    bool has_widths_ = false;

    std::unordered_map<std::uint32_t, float> cid_widths_;
    float dw_ = 1000.0F;
    std::vector<int> cid_to_gid_;

    std::unordered_map<std::uint32_t, char32_t> to_unicode_;
    int code_bytes_ = 1;
    std::string encoding_name_;

    struct GlyphKey {
        int glyph = 0;
        int xx = 0;
        int xy = 0;
        int yx = 0;
        int yy = 0;
        int qx = 0;
        int qy = 0;
        bool operator==(const GlyphKey& other) const {
            return glyph == other.glyph && xx == other.xx && xy == other.xy && yx == other.yx && yy == other.yy &&
                   qx == other.qx && qy == other.qy;
        }
    };
    struct GlyphKeyHash {
        std::size_t operator()(const GlyphKey& key) const {
            std::size_t h = static_cast<std::size_t>(key.glyph) * 1099511628211ULL;
            auto mix = [&](int value) {
                h ^= static_cast<std::size_t>(static_cast<std::uint32_t>(value));
                h *= 1099511628211ULL;
            };
            mix(key.xx);
            mix(key.xy);
            mix(key.yx);
            mix(key.yy);
            mix(key.qx);
            mix(key.qy);
            return h;
        }
    };

    mutable std::array<int, 256> glyph_cache_{};
    mutable std::unordered_map<std::uint32_t, int> glyph_cache_large_;
    std::unordered_map<int, Path> path_cache_;
    std::unordered_map<int, bool> empty_paths_;
    std::unordered_map<GlyphKey, std::shared_ptr<const GlyphMask>, GlyphKeyHash> mask_cache_;
    mutable std::mutex mutex_;
};

}  // namespace ag::pdf
