#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ag::pdf {

struct Name {
    std::string value;
};

struct PdfString {
    std::string bytes;
    bool hex = false;
};

struct Ref {
    int num = 0;
    int gen = 0;

    bool operator==(const Ref& other) const { return num == other.num && gen == other.gen; }
    bool operator!=(const Ref& other) const { return !(*this == other); }
};

struct Object;
using Array = std::vector<Object>;

struct Dict {
    std::map<std::string, Object, std::less<>> entries;

    const Object* find(std::string_view key) const;
    Object* find(std::string_view key);
    bool contains(std::string_view key) const;
    void set(std::string key, Object value);
};

struct Stream {
    Dict dict;
    std::vector<std::uint8_t> raw;
    int obj_num = 0;

    // Decoded payload cache for streams without image codecs. Guarded by the
    // document lock on fill; immutable once published.
    mutable bool decoded_ready = false;
    mutable std::vector<std::uint8_t> decoded;
};

class Object {
public:
    enum class Kind { Null, Bool, Int, Real, Name, String, Array, Dict, Ref, Stream };

    Object() = default;
    static Object null() { return Object(); }
    static Object boolean(bool value);
    static Object integer(std::int64_t value);
    static Object real(double value);
    static Object name(std::string value);
    static Object string(std::string bytes, bool hex = false);
    static Object array(Array value);
    static Object dict(Dict value);
    static Object ref(Ref value);
    static Object stream(std::shared_ptr<Stream> value);

    Kind kind() const { return static_cast<Kind>(value_.index()); }
    bool is_null() const { return kind() == Kind::Null; }
    bool is_bool() const;
    bool is_number() const;
    bool is_int() const { return kind() == Kind::Int; }
    bool is_name() const { return kind() == Kind::Name; }
    bool is_string() const { return kind() == Kind::String; }
    bool is_array() const { return kind() == Kind::Array; }
    bool is_dict() const { return kind() == Kind::Dict; }
    bool is_ref() const { return kind() == Kind::Ref; }
    bool is_stream() const { return kind() == Kind::Stream; }

    bool as_bool(bool fallback = false) const;
    std::int64_t as_int(std::int64_t fallback = 0) const;
    double as_number(double fallback = 0.0) const;
    std::string_view as_name(std::string_view fallback = {}) const;
    const PdfString* as_string() const;
    const Array* as_array() const;
    Array* as_array();
    const Dict* as_dict() const;
    Dict* as_dict();
    Ref as_ref() const;
    const Ref* ref_or_null() const;
    const Stream* as_stream() const;
    std::shared_ptr<Stream> stream_ptr() const;

private:
    std::variant<std::monostate, bool, std::int64_t, double, Name, PdfString, std::shared_ptr<Array>,
                 std::shared_ptr<Dict>, Ref, std::shared_ptr<Stream>>
        value_;
};

const Object* dict_get(const Dict& dict, std::string_view key);
const Object* dict_get(const Object& object, std::string_view key);
bool dict_bool(const Dict& dict, std::string_view key, bool fallback = false);
double dict_number(const Dict& dict, std::string_view key, double fallback = 0.0);
int dict_int(const Dict& dict, std::string_view key, int fallback = 0);

}  // namespace ag::pdf
