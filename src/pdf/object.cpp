#include "pdf/object.hpp"

#include <utility>

namespace ag::pdf {

const Object* Dict::find(std::string_view key) const {
    const auto it = entries.find(key);
    return it == entries.end() ? nullptr : &it->second;
}

Object* Dict::find(std::string_view key) {
    const auto it = entries.find(key);
    return it == entries.end() ? nullptr : &it->second;
}

bool Dict::contains(std::string_view key) const { return entries.find(key) != entries.end(); }

void Dict::set(std::string key, Object value) { entries.insert_or_assign(std::move(key), std::move(value)); }

Object Object::boolean(bool value) {
    Object out;
    out.value_ = value;
    return out;
}

Object Object::integer(std::int64_t value) {
    Object out;
    out.value_ = value;
    return out;
}

Object Object::real(double value) {
    Object out;
    out.value_ = value;
    return out;
}

Object Object::name(std::string value) {
    Object out;
    out.value_ = Name{std::move(value)};
    return out;
}

Object Object::string(std::string bytes, bool hex) {
    Object out;
    out.value_ = PdfString{std::move(bytes), hex};
    return out;
}

Object Object::array(Array value) {
    Object out;
    out.value_ = std::make_shared<Array>(std::move(value));
    return out;
}

Object Object::dict(Dict value) {
    Object out;
    out.value_ = std::make_shared<Dict>(std::move(value));
    return out;
}

Object Object::ref(Ref value) {
    Object out;
    out.value_ = value;
    return out;
}

Object Object::stream(std::shared_ptr<Stream> value) {
    Object out;
    out.value_ = std::move(value);
    return out;
}

bool Object::is_bool() const { return kind() == Kind::Bool; }

bool Object::is_number() const { return kind() == Kind::Int || kind() == Kind::Real; }

bool Object::as_bool(bool fallback) const {
    if (const auto* value = std::get_if<bool>(&value_); value != nullptr) return *value;
    return fallback;
}

std::int64_t Object::as_int(std::int64_t fallback) const {
    if (const auto* value = std::get_if<std::int64_t>(&value_); value != nullptr) return *value;
    if (const auto* value = std::get_if<double>(&value_); value != nullptr) return static_cast<std::int64_t>(*value);
    return fallback;
}

double Object::as_number(double fallback) const {
    if (const auto* value = std::get_if<double>(&value_); value != nullptr) return *value;
    if (const auto* value = std::get_if<std::int64_t>(&value_); value != nullptr) return static_cast<double>(*value);
    return fallback;
}

std::string_view Object::as_name(std::string_view fallback) const {
    if (const auto* value = std::get_if<Name>(&value_); value != nullptr) return value->value;
    return fallback;
}

const PdfString* Object::as_string() const { return std::get_if<PdfString>(&value_); }

const Array* Object::as_array() const {
    if (const auto* value = std::get_if<std::shared_ptr<Array>>(&value_); value != nullptr) return value->get();
    return nullptr;
}

Array* Object::as_array() {
    if (auto* value = std::get_if<std::shared_ptr<Array>>(&value_); value != nullptr) return value->get();
    return nullptr;
}

const Dict* Object::as_dict() const {
    if (const auto* value = std::get_if<std::shared_ptr<Dict>>(&value_); value != nullptr) return value->get();
    return nullptr;
}

Dict* Object::as_dict() {
    if (auto* value = std::get_if<std::shared_ptr<Dict>>(&value_); value != nullptr) return value->get();
    return nullptr;
}

Ref Object::as_ref() const {
    if (const auto* value = std::get_if<Ref>(&value_); value != nullptr) return *value;
    return {};
}

const Ref* Object::ref_or_null() const { return std::get_if<Ref>(&value_); }

const Stream* Object::as_stream() const {
    if (const auto* value = std::get_if<std::shared_ptr<Stream>>(&value_); value != nullptr) return value->get();
    return nullptr;
}

std::shared_ptr<Stream> Object::stream_ptr() const {
    if (const auto* value = std::get_if<std::shared_ptr<Stream>>(&value_); value != nullptr) return *value;
    return nullptr;
}

const Object* dict_get(const Dict& dict, std::string_view key) { return dict.find(key); }

const Object* dict_get(const Object& object, std::string_view key) {
    const Dict* dict = object.as_dict();
    return dict != nullptr ? dict->find(key) : nullptr;
}

bool dict_bool(const Dict& dict, std::string_view key, bool fallback) {
    const Object* value = dict.find(key);
    return value != nullptr ? value->as_bool(fallback) : fallback;
}

double dict_number(const Dict& dict, std::string_view key, double fallback) {
    const Object* value = dict.find(key);
    return value != nullptr ? value->as_number(fallback) : fallback;
}

int dict_int(const Dict& dict, std::string_view key, int fallback) {
    const Object* value = dict.find(key);
    return value != nullptr ? static_cast<int>(value->as_int(fallback)) : fallback;
}

}  // namespace ag::pdf
