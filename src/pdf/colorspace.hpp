#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "pdf/file.hpp"
#include "pdf/object.hpp"

namespace ag::pdf {

struct Color {
    float r = 0.0F;
    float g = 0.0F;
    float b = 0.0F;
    float a = 1.0F;
};

class PdfFunction {
public:
    static std::shared_ptr<PdfFunction> from_object(const File& file, const Object& object);
    int inputs() const { return inputs_; }
    int outputs() const { return outputs_; }
    int type() const { return type_; }
    const std::vector<float>& domain() const { return domain_; }
    void evaluate(const float* in, float* out) const;

private:
    int type_ = 2;
    int inputs_ = 1;
    int outputs_ = 1;
    std::vector<float> domain_;
    std::vector<float> range_;
    std::vector<float> c0_;
    std::vector<float> c1_;
    float exponent_ = 1.0F;
    std::vector<int> sizes_;
    std::vector<int> encode_;
    std::vector<float> decode_;
    std::vector<float> samples_;
    int bits_ = 8;
    std::vector<std::shared_ptr<PdfFunction>> functions_;
    std::vector<float> bounds_;
    std::vector<int> sub_encode_;
    void evaluate_sampled(const float* in, float* out) const;
};

class ColorSpace {
public:
    enum class Kind { Gray, Rgb, Cmyk, Indexed, Separation, DeviceN, Icc, Lab, Pattern, Unknown };
    static std::shared_ptr<ColorSpace> from_object(const File& file, const Object& object, int depth = 0);
    static std::shared_ptr<ColorSpace> pattern_space();
    static std::shared_ptr<ColorSpace> device_gray();
    static std::shared_ptr<ColorSpace> device_rgb();
    static std::shared_ptr<ColorSpace> device_cmyk();
    ~ColorSpace();

    Kind kind() const { return kind_; }
    int components() const { return components_; }
    bool is_pattern() const { return kind_ == Kind::Pattern; }
    bool uncolored_pattern() const { return uncolored_pattern_; }
    int pattern_base_components() const { return base_ ? base_->components() : 0; }
    Color to_rgb(const float* values) const;
    Color initial_color() const;

private:
    ColorSpace() = default;
    Kind kind_ = Kind::Gray;
    int components_ = 1;
    int hival_ = 0;
    std::vector<std::uint8_t> lookup_;
    std::shared_ptr<ColorSpace> base_;
    std::shared_ptr<ColorSpace> alternate_;
    std::shared_ptr<PdfFunction> function_;
    std::vector<float> white_point_;
    std::vector<float> matrix_;
    void* lcms_transform_ = nullptr;
    mutable std::mutex lcms_mutex_;
    bool uncolored_pattern_ = false;
    Color convert_generic(const float* values) const;
};

}  // namespace ag::pdf
