#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace hoodwink {

// Zero-dependency strict RFC 8259 JSON value, parser, serializer, and atomic file I/O.
class JsonValue {
public:
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue, std::less<>>;

    enum class Type : uint8_t {
        Null = 0,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    JsonValue() noexcept : data_(std::monostate{}) {}
    JsonValue(std::nullptr_t) noexcept : data_(std::monostate{}) {}
    JsonValue(bool b) noexcept : data_(b) {}
    JsonValue(int v) noexcept : data_(static_cast<double>(v)) {}
    JsonValue(int64_t v) noexcept : data_(static_cast<double>(v)) {}
    JsonValue(uint64_t v) noexcept : data_(static_cast<double>(v)) {}
    JsonValue(double v) noexcept : data_(v) {}
    JsonValue(const char* s) : data_(std::string(s ? s : "")) {}
    JsonValue(std::string s) : data_(std::move(s)) {}
    JsonValue(std::string_view s) : data_(std::string(s)) {}
    JsonValue(Array a) : data_(std::move(a)) {}
    JsonValue(Object o) : data_(std::move(o)) {}

    [[nodiscard]] Type type() const noexcept { return static_cast<Type>(data_.index()); }
    [[nodiscard]] bool is_null() const noexcept { return type() == Type::Null; }
    [[nodiscard]] bool is_bool() const noexcept { return type() == Type::Bool; }
    [[nodiscard]] bool is_number() const noexcept { return type() == Type::Number; }
    [[nodiscard]] bool is_string() const noexcept { return type() == Type::String; }
    [[nodiscard]] bool is_array() const noexcept { return type() == Type::Array; }
    [[nodiscard]] bool is_object() const noexcept { return type() == Type::Object; }

    [[nodiscard]] bool as_bool(bool fallback = false) const noexcept
    {
        return is_bool() ? std::get<bool>(data_) : fallback;
    }
    [[nodiscard]] double as_number(double fallback = 0.0) const noexcept
    {
        return is_number() ? std::get<double>(data_) : fallback;
    }
    [[nodiscard]] int64_t as_int64(int64_t fallback = 0) const noexcept;
    [[nodiscard]] int32_t as_int32(int32_t fallback = 0) const noexcept;
    [[nodiscard]] const std::string& as_string() const noexcept;
    [[nodiscard]] std::string as_string_or(std::string_view fallback) const;
    [[nodiscard]] const Array& as_array() const noexcept;
    [[nodiscard]] const Object& as_object() const noexcept;
    [[nodiscard]] Array* mutable_array() noexcept { return std::get_if<Array>(&data_); }
    [[nodiscard]] Object* mutable_object() noexcept { return std::get_if<Object>(&data_); }

    [[nodiscard]] const JsonValue* find(std::string_view key) const noexcept;
    [[nodiscard]] bool get_bool(std::string_view key, bool fallback) const noexcept;
    [[nodiscard]] double get_number(std::string_view key, double fallback) const noexcept;
    [[nodiscard]] int32_t get_int32(std::string_view key, int32_t fallback) const noexcept;
    [[nodiscard]] int64_t get_int64(std::string_view key, int64_t fallback) const noexcept;
    [[nodiscard]] std::string get_string(std::string_view key, std::string_view fallback = "") const;

    [[nodiscard]] std::string dump(bool pretty = true, int indent = 2) const;

    static std::optional<JsonValue> parse(std::string_view input, std::string* error_out = nullptr);
    static std::optional<JsonValue> load_file(const std::filesystem::path& path,
                                              std::string* error_out = nullptr);
    static bool save_file_atomic(const std::filesystem::path& path,
                                 const JsonValue& value,
                                 bool pretty = true,
                                 std::string* error_out = nullptr);

private:
    std::variant<std::monostate, bool, double, std::string, Array, Object> data_;
};

} // namespace hoodwink
