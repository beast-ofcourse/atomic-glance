#include "pdf/colorspace.hpp"

#include <lcms2.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ag::pdf {
namespace {

float clamp01(float value) { return std::clamp(value, 0.0F, 1.0F); }

std::vector<float> number_array(const File& file, const Object* object, std::vector<float> fallback = {}) {
    if (object == nullptr) return fallback;
    const Object resolved = file.resolve(*object);
    const Array* array = resolved.as_array();
    if (array == nullptr) return fallback;
    std::vector<float> out;
    out.reserve(array->size());
    for (const Object& item : *array) out.push_back(static_cast<float>(file.resolve(item).as_number()));
    return out;
}

Color cmyk_to_rgb(float c, float m, float y, float k) {
    return Color{clamp01((1.0F - c) * (1.0F - k)), clamp01((1.0F - m) * (1.0F - k)),
                 clamp01((1.0F - y) * (1.0F - k)), 1.0F};
}

}  // namespace

std::shared_ptr<PdfFunction> PdfFunction::from_object(const File& file, const Object& object) {
    const Object resolved = file.resolve(object);
    const Stream* stream = resolved.as_stream();
    const Dict* dict = stream != nullptr ? &stream->dict : resolved.as_dict();
    if (dict == nullptr) return nullptr;
    auto function = std::shared_ptr<PdfFunction>(new PdfFunction());
    function->type_ = dict_int(*dict, "FunctionType", 2);
    function->domain_ = number_array(file, dict->find("Domain"), {0.0F, 1.0F});
    if (function->domain_.size() < 2) function->domain_ = {0.0F, 1.0F};
    function->inputs_ = static_cast<int>(function->domain_.size() / 2);
    function->range_ = number_array(file, dict->find("Range"));
    const bool has_range = !function->range_.empty();
    if (function->range_.empty()) function->range_ = {0.0F, 1.0F};
    function->outputs_ = static_cast<int>(function->range_.size() / 2);

    if (function->type_ == 0) {
        function->sizes_.clear();
        for (float v : number_array(file, dict->find("Size"))) function->sizes_.push_back(static_cast<int>(v));
        for (float v : number_array(file, dict->find("Encode"))) function->encode_.push_back(static_cast<int>(v));
        if (function->encode_.size() != static_cast<std::size_t>(function->inputs_ * 2)) {
            function->encode_.clear();
            for (int i = 0; i < function->inputs_; ++i) {
                function->encode_.push_back(0);
                function->encode_.push_back(function->sizes_.empty() ? 0 : function->sizes_[static_cast<std::size_t>(i)] - 1);
            }
        }
        function->decode_ = number_array(file, dict->find("Decode"));
        if (function->decode_.size() != static_cast<std::size_t>(function->outputs_ * 2)) {
            function->decode_.clear();
            for (int i = 0; i < function->outputs_; ++i) {
                function->decode_.push_back(function->range_[static_cast<std::size_t>(i * 2)]);
                function->decode_.push_back(function->range_[static_cast<std::size_t>(i * 2 + 1)]);
            }
        }
        function->bits_ = dict_int(*dict, "BitsPerSample", 8);
        if (stream != nullptr) {
            const auto bytes = file.decoded_stream(*stream);
            const int bps = std::max(1, function->bits_);
            std::size_t total = 1;
            for (int size : function->sizes_) total *= static_cast<std::size_t>(std::max(1, size));
            total *= static_cast<std::size_t>(function->outputs_);
            function->samples_.reserve(total);
            const std::uint8_t* ptr = bytes->data();
            const std::size_t bit_size = bytes->size() * 8;
            for (std::size_t i = 0; i < total; ++i) {
                const std::size_t bit = i * static_cast<std::size_t>(bps);
                if (bit + static_cast<std::size_t>(bps) > bit_size) break;
                std::uint32_t value = 0;
                for (int b = 0; b < bps; ++b) {
                    const std::size_t at = bit + static_cast<std::size_t>(b);
                    value = (value << 1) | ((ptr[at / 8] >> (7 - (at % 8))) & 1U);
                }
                function->samples_.push_back(static_cast<float>(value) / static_cast<float>((1U << bps) - 1U));
            }
        }
    } else if (function->type_ == 2) {
        function->c0_ = number_array(file, dict->find("C0"), {0.0F});
        function->c1_ = number_array(file, dict->find("C1"), {1.0F});
        function->exponent_ = static_cast<float>(dict_number(*dict, "N", 1.0));
        if (!has_range) {
            function->outputs_ = std::max(static_cast<int>(function->c0_.size()),
                                          static_cast<int>(function->c1_.size()));
        }
    } else if (function->type_ == 3) {
        const Object* funcs = dict->find("Functions");
        const Object funcs_resolved = funcs != nullptr ? file.resolve(*funcs) : Object::null();
        if (const Array* array = funcs_resolved.as_array(); array != nullptr) {
            for (const Object& item : *array) {
                if (auto fn = from_object(file, item)) function->functions_.push_back(std::move(fn));
            }
        }
        function->bounds_ = number_array(file, dict->find("Bounds"));
        for (float v : number_array(file, dict->find("Encode"))) function->sub_encode_.push_back(static_cast<int>(v));
    }
    return function;
}

void PdfFunction::evaluate_sampled(const float* in, float* out) const {
    if (sizes_.empty() || samples_.empty()) {
        for (int i = 0; i < outputs_; ++i) out[i] = 0.0F;
        return;
    }
    std::vector<float> coordinates(static_cast<std::size_t>(inputs_));
    for (int i = 0; i < inputs_; ++i) {
        const float lo = domain_[static_cast<std::size_t>(i * 2)];
        const float hi = domain_[static_cast<std::size_t>(i * 2 + 1)];
        const float t = clamp01((in[i] - lo) / (hi - lo == 0.0F ? 1.0F : hi - lo));
        const float e0 = static_cast<float>(encode_[static_cast<std::size_t>(i * 2)]);
        const float e1 = static_cast<float>(encode_[static_cast<std::size_t>(i * 2 + 1)]);
        coordinates[static_cast<std::size_t>(i)] = e0 + t * (e1 - e0);
    }
    for (int o = 0; o < outputs_; ++o) {
        float value = 0.0F;
        // Multilinear interpolation over the sample grid.
        const int grid = 1 << inputs_;
        for (int mask = 0; mask < grid; ++mask) {
            float weight = 1.0F;
            std::size_t index = 0;
            std::size_t stride = 1;
            for (int i = inputs_ - 1; i >= 0; --i) {
                const int size = std::max(1, sizes_[static_cast<std::size_t>(i)]);
                const float coord = std::clamp(coordinates[static_cast<std::size_t>(i)], 0.0F,
                                               static_cast<float>(size - 1));
                const int base = static_cast<int>(std::floor(coord));
                const int upper = std::min(size - 1, base + 1);
                const float frac = coord - static_cast<float>(base);
                const bool hi = ((mask >> i) & 1) != 0;
                weight *= hi ? frac : (1.0F - frac);
                index += static_cast<std::size_t>(hi ? upper : base) * stride;
                stride *= static_cast<std::size_t>(size);
            }
            const std::size_t sample_index = (index * static_cast<std::size_t>(outputs_)) + static_cast<std::size_t>(o);
            if (sample_index < samples_.size()) value += weight * samples_[sample_index];
        }
        const float d0 = decode_[static_cast<std::size_t>(o * 2)];
        const float d1 = decode_[static_cast<std::size_t>(o * 2 + 1)];
        out[o] = d0 + value * (d1 - d0);
    }
}

void PdfFunction::evaluate(const float* in, float* out) const {
    if (type_ == 0) {
        evaluate_sampled(in, out);
    } else if (type_ == 2) {
        for (int o = 0; o < outputs_; ++o) {
            const float c0 = c0_.empty() ? 0.0F : c0_[static_cast<std::size_t>(std::min<std::size_t>(o, c0_.size() - 1))];
            const float c1 = c1_.empty() ? 1.0F : c1_[static_cast<std::size_t>(std::min<std::size_t>(o, c1_.size() - 1))];
            float x = in[std::min(o, inputs_ - 1)];
            const float lo = domain_[static_cast<std::size_t>(std::min(o, inputs_ - 1) * 2)];
            const float hi = domain_[static_cast<std::size_t>(std::min(o, inputs_ - 1) * 2 + 1)];
            x = clamp01((x - lo) / (hi - lo == 0.0F ? 1.0F : hi - lo));
            if (exponent_ == 1.0F) {
                out[o] = c0 + x * (c1 - c0);
            } else if (exponent_ > 0.0F) {
                out[o] = c0 + std::pow(x, exponent_) * (c1 - c0);
            } else {
                out[o] = c1;
            }
        }
    } else if (type_ == 3) {
        const int count = static_cast<int>(functions_.size());
        if (count == 0) {
            for (int o = 0; o < outputs_; ++o) out[o] = 0.0F;
            return;
        }
        int part = 0;
        const float x = in[0];
        while (part < count - 1 && part < static_cast<int>(bounds_.size()) && x >= bounds_[static_cast<std::size_t>(part)]) {
            ++part;
        }
        const float lo = part == 0 ? domain_[0] : bounds_[static_cast<std::size_t>(part - 1)];
        const float hi = part == count - 1 ? domain_[1] : bounds_[static_cast<std::size_t>(part)];
        const float t = clamp01((x - lo) / (hi - lo == 0.0F ? 1.0F : hi - lo));
        float sub_in[1] = {t};
        if (part < static_cast<int>(functions_.size()) && functions_[static_cast<std::size_t>(part)]) {
            const auto& fn = functions_[static_cast<std::size_t>(part)];
            sub_in[0] = static_cast<float>(sub_encode_.size() > static_cast<std::size_t>(part * 2)
                                               ? sub_encode_[static_cast<std::size_t>(part * 2)]
                                               : 0) +
                        t * static_cast<float>(sub_encode_.size() > static_cast<std::size_t>(part * 2 + 1)
                                                   ? sub_encode_[static_cast<std::size_t>(part * 2 + 1)]
                                                   : 1);
            (void)fn->inputs();
            fn->evaluate(sub_in, out);
        }
    } else {
        for (int o = 0; o < outputs_; ++o) out[o] = 0.0F;
    }
}

ColorSpace::~ColorSpace() {
    if (lcms_transform_ != nullptr) {
        cmsDeleteTransform(static_cast<cmsHTRANSFORM>(lcms_transform_));
        lcms_transform_ = nullptr;
    }
}

std::shared_ptr<ColorSpace> ColorSpace::pattern_space() {
    static const std::shared_ptr<ColorSpace> pattern = [] {
        auto cs = std::shared_ptr<ColorSpace>(new ColorSpace());
        cs->kind_ = Kind::Pattern;
        cs->components_ = 0;
        return cs;
    }();
    return pattern;
}

std::shared_ptr<ColorSpace> ColorSpace::device_gray() {
    auto cs = std::shared_ptr<ColorSpace>(new ColorSpace());
    cs->kind_ = Kind::Gray;
    cs->components_ = 1;
    return cs;
}

std::shared_ptr<ColorSpace> ColorSpace::device_rgb() {
    auto cs = std::shared_ptr<ColorSpace>(new ColorSpace());
    cs->kind_ = Kind::Rgb;
    cs->components_ = 3;
    return cs;
}

std::shared_ptr<ColorSpace> ColorSpace::device_cmyk() {
    auto cs = std::shared_ptr<ColorSpace>(new ColorSpace());
    cs->kind_ = Kind::Cmyk;
    cs->components_ = 4;
    return cs;
}

std::shared_ptr<ColorSpace> ColorSpace::from_object(const File& file, const Object& object, int depth) {
    if (depth > 12) return device_gray();
    const Object resolved = file.resolve(object);
    if (resolved.is_name()) {
        const std::string_view name = resolved.as_name();
        if (name == "DeviceGray" || name == "G" || name == "CalGray") return device_gray();
        if (name == "DeviceRGB" || name == "RGB" || name == "CalRGB") return device_rgb();
        if (name == "DeviceCMYK" || name == "CMYK") return device_cmyk();
        if (name == "Pattern") {
            auto cs = std::shared_ptr<ColorSpace>(new ColorSpace());
            cs->kind_ = Kind::Pattern;
            cs->components_ = 1;
            return cs;
        }
        return device_gray();
    }
    const Array* array = resolved.as_array();
    if (array == nullptr || array->empty()) return device_gray();
    const std::string_view name = (*array)[0].as_name();
    if (name == "DeviceGray" || name == "CalGray") return device_gray();
    if (name == "DeviceRGB" || name == "CalRGB") return device_rgb();
    if (name == "DeviceCMYK") return device_cmyk();
    if (name == "Pattern") {
        auto cs = std::shared_ptr<ColorSpace>(new ColorSpace());
        cs->kind_ = Kind::Pattern;
        cs->components_ = 1;
        if (array->size() >= 2) {
            cs->uncolored_pattern_ = true;
            cs->base_ = from_object(file, (*array)[1], depth + 1);
            cs->components_ = cs->base_->components();
        }
        return cs;
    }
    if (name == "ICCBased" && array->size() >= 2) {
        const Object stream_obj = file.resolve((*array)[1]);
        const Stream* stream = stream_obj.as_stream();
        if (stream != nullptr) {
            const int n = dict_int(stream->dict, "N", 3);
            auto cs = std::shared_ptr<ColorSpace>(new ColorSpace());
            cs->kind_ = Kind::Icc;
            cs->components_ = n;
            const Object* alt = stream->dict.find("Alternate");
            if (alt != nullptr) cs->alternate_ = from_object(file, *alt, depth + 1);
            if (alt == nullptr) {
                cs->alternate_ = n == 1 ? device_gray() : (n == 4 ? device_cmyk() : device_rgb());
            }
            try {
                const auto profile_bytes = file.decoded_stream(*stream);
                cmsHPROFILE profile = cmsOpenProfileFromMem(profile_bytes->data(),
                                                            static_cast<cmsUInt32Number>(profile_bytes->size()));
                if (profile != nullptr) {
                    cmsHPROFILE srgb = cmsCreate_sRGBProfile();
                    cmsUInt32Number in_format = n == 1 ? (TYPE_GRAY_8) : (n == 4 ? (TYPE_CMYK_8) : (TYPE_RGB_8));
                    cmsHTRANSFORM transform =
                        cmsCreateTransform(profile, in_format, srgb, TYPE_RGB_8, INTENT_PERCEPTUAL, 0);
                    cmsCloseProfile(profile);
                    cmsCloseProfile(srgb);
                    if (transform != nullptr) cs->lcms_transform_ = transform;
                }
            } catch (...) {
                cs->lcms_transform_ = nullptr;
            }
            return cs;
        }
    }
    if (name == "Indexed" && array->size() >= 4) {
        auto cs = std::shared_ptr<ColorSpace>(new ColorSpace());
        cs->kind_ = Kind::Indexed;
        cs->components_ = 1;
        cs->base_ = from_object(file, (*array)[1], depth + 1);
        cs->hival_ = std::clamp(static_cast<int>(file.resolve((*array)[2]).as_int()), 0, 255);
        const Object lookup_obj = file.resolve((*array)[3]);
        const int base_components = std::max(1, cs->base_ ? cs->base_->components() : 1);
        if (const PdfString* str = lookup_obj.as_string(); str != nullptr) {
            cs->lookup_.assign(str->bytes.begin(), str->bytes.end());
        } else if (const Stream* stream = lookup_obj.as_stream(); stream != nullptr) {
            try {
                const auto bytes = file.decoded_stream(*stream);
                cs->lookup_.assign(bytes->begin(), bytes->end());
            } catch (...) {
            }
        }
        cs->lookup_.resize(static_cast<std::size_t>(cs->hival_ + 1) * static_cast<std::size_t>(base_components), 0);
        return cs;
    }
    if ((name == "Separation" || name == "DeviceN") && array->size() >= 4) {
        auto cs = std::shared_ptr<ColorSpace>(new ColorSpace());
        cs->kind_ = name == "Separation" ? Kind::Separation : Kind::DeviceN;
        if (name == "Separation") {
            cs->components_ = 1;
        } else {
            const Object names_obj = file.resolve((*array)[1]);
            const Array* names = names_obj.as_array();
            cs->components_ = names != nullptr ? static_cast<int>(names->size()) : 1;
        }
        cs->alternate_ = from_object(file, (*array)[2], depth + 1);
        cs->function_ = PdfFunction::from_object(file, (*array)[3]);
        return cs;
    }
    if (name == "Lab") {
        auto cs = std::shared_ptr<ColorSpace>(new ColorSpace());
        cs->kind_ = Kind::Lab;
        cs->components_ = 3;
        return cs;
    }
    return device_gray();
}

Color ColorSpace::convert_generic(const float* values) const {
    switch (kind_) {
        case Kind::Gray:
            return Color{clamp01(values[0]), clamp01(values[0]), clamp01(values[0]), 1.0F};
        case Kind::Rgb:
            return Color{clamp01(values[0]), clamp01(values[1]), clamp01(values[2]), 1.0F};
        case Kind::Cmyk:
            return cmyk_to_rgb(clamp01(values[0]), clamp01(values[1]), clamp01(values[2]), clamp01(values[3]));
        case Kind::Separation:
        case Kind::DeviceN: {
            float converted[8] = {};
            const int outputs = alternate_ ? alternate_->components() : 1;
            if (function_ && outputs <= 8) {
                function_->evaluate(values, converted);
            }
            if (alternate_) return alternate_->to_rgb(converted);
            return Color{converted[0], converted[0], converted[0], 1.0F};
        }
        case Kind::Lab: {
            const float L = clamp01(values[0]) * 100.0F;
            const float a = (values[1] - 0.5F) * 255.0F;
            const float b = (values[2] - 0.5F) * 255.0F;
            const float fy = (L + 16.0F) / 116.0F;
            const float fx = fy + a / 500.0F;
            const float fz = fy - b / 200.0F;
            auto inv = [](float t) { return t * t * t > 0.008856F ? t * t * t : (t - 16.0F / 116.0F) / 7.787F; };
            const float x = inv(fx) * 0.95047F;
            const float y = inv(fy);
            const float z = inv(fz) * 1.08883F;
            float r = x * 3.2406F - y * 1.5372F - z * 0.4986F;
            float g = -x * 0.9689F + y * 1.8758F + z * 0.0415F;
            float bl = x * 0.0557F - y * 0.2040F + z * 1.0570F;
            auto gamma = [](float v) {
                v = clamp01(v);
                return v <= 0.0031308F ? 12.92F * v : 1.055F * std::pow(v, 1.0F / 2.4F) - 0.055F;
            };
            return Color{gamma(r), gamma(g), gamma(bl), 1.0F};
        }
        default:
            return Color{0.0F, 0.0F, 0.0F, 1.0F};
    }
}

Color ColorSpace::to_rgb(const float* values) const {
    if (kind_ == Kind::Indexed) {
        const int index = std::clamp(static_cast<int>(std::lround(values[0])), 0, hival_);
        const int base_components = std::max(1, base_ ? base_->components() : 1);
        float comps[8] = {};
        for (int i = 0; i < base_components && i < 8; ++i) {
            const std::size_t at = static_cast<std::size_t>(index * base_components + i);
            comps[i] = at < lookup_.size() ? static_cast<float>(lookup_[at]) / 255.0F : 0.0F;
        }
        if (base_) return base_->to_rgb(comps);
        return Color{comps[0], comps[0], comps[0], 1.0F};
    }
    if (kind_ == Kind::Icc && lcms_transform_ != nullptr) {
        std::lock_guard lock(lcms_mutex_);
        std::uint8_t input[4] = {};
        for (int i = 0; i < components_ && i < 4; ++i) {
            input[i] = static_cast<std::uint8_t>(std::lround(clamp01(values[i]) * 255.0F));
        }
        std::uint8_t rgb[3] = {};
        cmsDoTransform(static_cast<cmsHTRANSFORM>(lcms_transform_), input, rgb, 1);
        return Color{static_cast<float>(rgb[0]) / 255.0F, static_cast<float>(rgb[1]) / 255.0F,
                     static_cast<float>(rgb[2]) / 255.0F, 1.0F};
    }
    if (kind_ == Kind::Icc && alternate_) return alternate_->to_rgb(values);
    if (kind_ == Kind::Pattern) return Color{0.0F, 0.0F, 0.0F, 1.0F};
    return convert_generic(values);
}

Color ColorSpace::initial_color() const {
    if (kind_ == Kind::Gray) return Color{0.0F, 0.0F, 0.0F, 1.0F};
    if (kind_ == Kind::Cmyk) return cmyk_to_rgb(0.0F, 0.0F, 0.0F, 1.0F);
    if (kind_ == Kind::Indexed) {
        const float zero = 0.0F;
        return to_rgb(&zero);
    }
    if (kind_ == Kind::Separation || kind_ == Kind::DeviceN) {
        float values[8] = {};
        for (int i = 0; i < components_ && i < 8; ++i) values[i] = 0.0F;
        return convert_generic(values);
    }
    return Color{0.0F, 0.0F, 0.0F, 1.0F};
}

}  // namespace ag::pdf
