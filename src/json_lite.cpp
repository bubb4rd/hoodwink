#include "hoodwink/json_lite.hpp"

#include <atomic>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace hoodwink {

namespace {

const std::string kEmptyString;
const JsonValue::Array kEmptyArray;
const JsonValue::Object kEmptyObject;

class Parser {
public:
    explicit Parser(std::string_view input) noexcept : in_(input) {}

    std::optional<JsonValue> parse_root(std::string* err)
    {
        skip_ws();
        auto val = parse_value(err);
        if (!val.has_value())
            return std::nullopt;
        skip_ws();
        if (pos_ != in_.size()) {
            set_err(err, "trailing characters after JSON root");
            return std::nullopt;
        }
        return val;
    }

private:
    static constexpr int kMaxDepth = 64;

    void set_err(std::string* err, std::string_view msg) const
    {
        if (err) {
            *err = "JSON error at offset " + std::to_string(pos_) + ": " + std::string(msg);
        }
    }

    void skip_ws() noexcept
    {
        while (pos_ < in_.size()) {
            const char c = in_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool match(char expected) noexcept
    {
        if (pos_ < in_.size() && in_[pos_] == expected) {
            ++pos_;
            return true;
        }
        return false;
    }

    std::optional<JsonValue> parse_value(std::string* err, int depth = 0)
    {
        if (depth > kMaxDepth) {
            set_err(err, "maximum nesting depth exceeded");
            return std::nullopt;
        }
        skip_ws();
        if (pos_ >= in_.size()) {
            set_err(err, "unexpected end of input");
            return std::nullopt;
        }
        const char c = in_[pos_];
        if (c == '{')
            return parse_object(err, depth + 1);
        if (c == '[')
            return parse_array(err, depth + 1);
        if (c == '"') {
            auto s = parse_string(err);
            if (!s.has_value())
                return std::nullopt;
            return JsonValue(std::move(*s));
        }
        if (c == 't')
            return parse_literal("true", JsonValue(true), err);
        if (c == 'f')
            return parse_literal("false", JsonValue(false), err);
        if (c == 'n')
            return parse_literal("null", JsonValue(nullptr), err);
        if (c == '-' || (c >= '0' && c <= '9'))
            return parse_number(err);

        set_err(err, "unexpected token");
        return std::nullopt;
    }

    std::optional<JsonValue> parse_literal(std::string_view lit, JsonValue val, std::string* err)
    {
        if (in_.substr(pos_, lit.size()) == lit) {
            pos_ += lit.size();
            return val;
        }
        set_err(err, "invalid literal");
        return std::nullopt;
    }

    std::optional<JsonValue> parse_number(std::string* err)
    {
        const size_t start = pos_;
        if (match('-')) {
            if (pos_ >= in_.size()) {
                set_err(err, "invalid negative number");
                return std::nullopt;
            }
        }
        if (match('0')) {
            if (pos_ < in_.size() && in_[pos_] >= '0' && in_[pos_] <= '9') {
                set_err(err, "leading zero in number");
                return std::nullopt;
            }
        } else if (pos_ < in_.size() && in_[pos_] >= '1' && in_[pos_] <= '9') {
            while (pos_ < in_.size() && in_[pos_] >= '0' && in_[pos_] <= '9')
                ++pos_;
        } else {
            set_err(err, "expected digit");
            return std::nullopt;
        }

        if (match('.')) {
            if (pos_ >= in_.size() || in_[pos_] < '0' || in_[pos_] > '9') {
                set_err(err, "expected fraction digits");
                return std::nullopt;
            }
            while (pos_ < in_.size() && in_[pos_] >= '0' && in_[pos_] <= '9')
                ++pos_;
        }
        if (pos_ < in_.size() && (in_[pos_] == 'e' || in_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < in_.size() && (in_[pos_] == '+' || in_[pos_] == '-'))
                ++pos_;
            if (pos_ >= in_.size() || in_[pos_] < '0' || in_[pos_] > '9') {
                set_err(err, "expected exponent digits");
                return std::nullopt;
            }
            while (pos_ < in_.size() && in_[pos_] >= '0' && in_[pos_] <= '9')
                ++pos_;
        }

        const std::string_view token = in_.substr(start, pos_ - start);
        double v = 0.0;
        const auto fc = std::from_chars(token.data(), token.data() + token.size(), v);
        if (fc.ec != std::errc{} || fc.ptr != token.data() + token.size() || !std::isfinite(v)) {
            set_err(err, "number out of range");
            return std::nullopt;
        }
        return JsonValue(v);
    }

    static bool append_utf8(std::string& out, uint32_t cp)
    {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            return false;
        }
        return true;
    }

    std::optional<uint32_t> parse_hex4(std::string* err)
    {
        if (pos_ + 4 > in_.size()) {
            set_err(err, "truncated unicode escape");
            return std::nullopt;
        }
        uint32_t val = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = in_[pos_++];
            val <<= 4u;
            if (c >= '0' && c <= '9')
                val |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f')
                val |= static_cast<uint32_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F')
                val |= static_cast<uint32_t>(10 + (c - 'A'));
            else {
                set_err(err, "invalid hex digit in unicode escape");
                return std::nullopt;
            }
        }
        return val;
    }

    std::optional<std::string> parse_string(std::string* err)
    {
        if (!match('"')) {
            set_err(err, "expected '\"'");
            return std::nullopt;
        }
        std::string out;
        while (pos_ < in_.size()) {
            const unsigned char uc = static_cast<unsigned char>(in_[pos_++]);
            if (uc == '"')
                return out;
            if (uc < 0x20u) {
                set_err(err, "unescaped control character in string");
                return std::nullopt;
            }
            if (uc != '\\') {
                out.push_back(static_cast<char>(uc));
                continue;
            }
            if (pos_ >= in_.size()) {
                set_err(err, "truncated escape sequence");
                return std::nullopt;
            }
            const char esc = in_[pos_++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                auto cp = parse_hex4(err);
                if (!cp.has_value())
                    return std::nullopt;
                uint32_t code = *cp;
                if (code >= 0xD800u && code <= 0xDBFFu) {
                    if (pos_ + 2 <= in_.size() && in_[pos_] == '\\' && in_[pos_ + 1] == 'u') {
                        const size_t saved_pos = pos_;
                        pos_ += 2;
                        auto low = parse_hex4(err);
                        if (!low.has_value())
                            return std::nullopt;
                        if (*low >= 0xDC00u && *low <= 0xDFFFu) {
                            code = 0x10000u + (((code - 0xD800u) << 10u) | (*low - 0xDC00u));
                        } else {
                            // Not a low surrogate: emit U+FFFD for unpaired high surrogate and rewind
                            // so the following \uXXXX escape is parsed normally.
                            code = 0xFFFDu;
                            pos_ = saved_pos;
                        }
                    } else {
                        code = 0xFFFDu;
                    }
                } else if (code >= 0xDC00u && code <= 0xDFFFu) {
                    code = 0xFFFDu;
                }
                append_utf8(out, code);
                break;
            }
            default:
                set_err(err, "invalid escape character");
                return std::nullopt;
            }
        }
        set_err(err, "unterminated string");
        return std::nullopt;
    }

    std::optional<JsonValue> parse_array(std::string* err, int depth)
    {
        ++pos_; // '['
        JsonValue::Array arr;
        skip_ws();
        if (match(']'))
            return JsonValue(std::move(arr));
        while (true) {
            auto item = parse_value(err, depth);
            if (!item.has_value())
                return std::nullopt;
            arr.push_back(std::move(*item));
            skip_ws();
            if (match(']'))
                return JsonValue(std::move(arr));
            if (!match(',')) {
                set_err(err, "expected ',' or ']' in array");
                return std::nullopt;
            }
        }
    }

    std::optional<JsonValue> parse_object(std::string* err, int depth)
    {
        ++pos_; // '{'
        JsonValue::Object obj;
        skip_ws();
        if (match('}'))
            return JsonValue(std::move(obj));
        while (true) {
            skip_ws();
            auto key = parse_string(err);
            if (!key.has_value())
                return std::nullopt;
            skip_ws();
            if (!match(':')) {
                set_err(err, "expected ':' after object key");
                return std::nullopt;
            }
            auto val = parse_value(err, depth);
            if (!val.has_value())
                return std::nullopt;
            obj.insert_or_assign(std::move(*key), std::move(*val));
            skip_ws();
            if (match('}'))
                return JsonValue(std::move(obj));
            if (!match(',')) {
                set_err(err, "expected ',' or '}' in object");
                return std::nullopt;
            }
        }
    }

    std::string_view in_;
    size_t pos_ = 0;
};

void escape_string(std::string& out, std::string_view s)
{
    out.push_back('"');
    for (const unsigned char c : s) {
        switch (c) {
        case '"': out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\b': out.append("\\b"); break;
        case '\f': out.append("\\f"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (c < 0x20u) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out.append(buf);
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

void dump_impl(const JsonValue& v, std::string& out, bool pretty, int indent, int level)
{
    switch (v.type()) {
    case JsonValue::Type::Null:
        out.append("null");
        break;
    case JsonValue::Type::Bool:
        out.append(v.as_bool() ? "true" : "false");
        break;
    case JsonValue::Type::Number: {
        const double d = v.as_number();
        if (!std::isfinite(d)) {
            out.append("0");
            break;
        }
        const double rounded = std::round(d);
        if (std::abs(d - rounded) < 1e-9 && std::abs(rounded) < 9e15) {
            out.append(std::to_string(static_cast<int64_t>(rounded)));
        } else {
            char buf[64];
            const auto tc = std::to_chars(buf, buf + sizeof(buf), d, std::chars_format::general, 12);
            if (tc.ec == std::errc{}) {
                out.append(buf, static_cast<size_t>(tc.ptr - buf));
            } else {
                out.append("0");
            }
        }
        break;
    }
    case JsonValue::Type::String:
        escape_string(out, v.as_string());
        break;
    case JsonValue::Type::Array: {
        const auto& arr = v.as_array();
        out.push_back('[');
        if (!arr.empty()) {
            for (size_t i = 0; i < arr.size(); ++i) {
                if (i > 0)
                    out.push_back(',');
                if (pretty) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>((level + 1) * indent), ' ');
                }
                dump_impl(arr[i], out, pretty, indent, level + 1);
            }
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<size_t>(level * indent), ' ');
            }
        }
        out.push_back(']');
        break;
    }
    case JsonValue::Type::Object: {
        const auto& obj = v.as_object();
        out.push_back('{');
        if (!obj.empty()) {
            bool first = true;
            for (const auto& [k, val] : obj) {
                if (!first)
                    out.push_back(',');
                first = false;
                if (pretty) {
                    out.push_back('\n');
                    out.append(static_cast<size_t>((level + 1) * indent), ' ');
                }
                escape_string(out, k);
                out.append(pretty ? ": " : ":");
                dump_impl(val, out, pretty, indent, level + 1);
            }
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<size_t>(level * indent), ' ');
            }
        }
        out.push_back('}');
        break;
    }
    }
}

} // namespace

int64_t JsonValue::as_int64(int64_t fallback) const noexcept
{
    if (!is_number())
        return fallback;
    const double d = std::get<double>(data_);
    if (!std::isfinite(d))
        return fallback;
    // Clamp strictly inside representable int64 bounds to prevent UB on float->int cast.
    constexpr double kMinI64 = -9223372036854774784.0;
    constexpr double kMaxI64 = 9223372036854774784.0;
    if (d <= kMinI64)
        return std::numeric_limits<int64_t>::min();
    if (d >= kMaxI64)
        return std::numeric_limits<int64_t>::max();
    return static_cast<int64_t>(d);
}

int32_t JsonValue::as_int32(int32_t fallback) const noexcept
{
    if (!is_number())
        return fallback;
    const double d = std::get<double>(data_);
    if (!std::isfinite(d))
        return fallback;
    if (d <= static_cast<double>(std::numeric_limits<int32_t>::min()))
        return std::numeric_limits<int32_t>::min();
    if (d >= static_cast<double>(std::numeric_limits<int32_t>::max()))
        return std::numeric_limits<int32_t>::max();
    return static_cast<int32_t>(d);
}

const std::string& JsonValue::as_string() const noexcept
{
    if (const auto* s = std::get_if<std::string>(&data_))
        return *s;
    return kEmptyString;
}

std::string JsonValue::as_string_or(std::string_view fallback) const
{
    if (const auto* s = std::get_if<std::string>(&data_))
        return *s;
    return std::string(fallback);
}

const JsonValue::Array& JsonValue::as_array() const noexcept
{
    if (const auto* a = std::get_if<Array>(&data_))
        return *a;
    return kEmptyArray;
}

const JsonValue::Object& JsonValue::as_object() const noexcept
{
    if (const auto* o = std::get_if<Object>(&data_))
        return *o;
    return kEmptyObject;
}

const JsonValue* JsonValue::find(std::string_view key) const noexcept
{
    const auto* obj = std::get_if<Object>(&data_);
    if (!obj)
        return nullptr;
    const auto it = obj->find(key);
    return it == obj->end() ? nullptr : &it->second;
}

bool JsonValue::get_bool(std::string_view key, bool fallback) const noexcept
{
    const auto* v = find(key);
    return v ? v->as_bool(fallback) : fallback;
}

double JsonValue::get_number(std::string_view key, double fallback) const noexcept
{
    const auto* v = find(key);
    return v ? v->as_number(fallback) : fallback;
}

int32_t JsonValue::get_int32(std::string_view key, int32_t fallback) const noexcept
{
    const auto* v = find(key);
    return v ? v->as_int32(fallback) : fallback;
}

int64_t JsonValue::get_int64(std::string_view key, int64_t fallback) const noexcept
{
    const auto* v = find(key);
    return v ? v->as_int64(fallback) : fallback;
}

std::string JsonValue::get_string(std::string_view key, std::string_view fallback) const
{
    const auto* v = find(key);
    return v ? v->as_string_or(fallback) : std::string(fallback);
}

std::string JsonValue::dump(bool pretty, int indent) const
{
    std::string out;
    out.reserve(256);
    dump_impl(*this, out, pretty, indent, 0);
    if (pretty)
        out.push_back('\n');
    return out;
}

std::optional<JsonValue> JsonValue::parse(std::string_view input, std::string* error_out)
{
    // Strip optional UTF-8 BOM.
    if (input.size() >= 3 &&
        static_cast<unsigned char>(input[0]) == 0xEF &&
        static_cast<unsigned char>(input[1]) == 0xBB &&
        static_cast<unsigned char>(input[2]) == 0xBF) {
        input.remove_prefix(3);
    }
    Parser p(input);
    return p.parse_root(error_out);
}

std::optional<JsonValue> JsonValue::load_file(const std::filesystem::path& path,
                                              std::string* error_out)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error_out)
            *error_out = "could not open file: " + path.string();
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return parse(ss.str(), error_out);
}

bool JsonValue::save_file_atomic(const std::filesystem::path& path,
                                 const JsonValue& value,
                                 bool pretty,
                                 std::string* error_out)
{
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            if (error_out)
                *error_out = "failed to create parent directory: " + ec.message();
            return false;
        }
    }

    static std::atomic<uint64_t> s_tmp_seq{1};
    const uint64_t seq = s_tmp_seq.fetch_add(1, std::memory_order_relaxed);
    auto tmp_path = path;
    tmp_path += ".tmp." + std::to_string(seq);
    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (error_out)
                *error_out = "failed to open temp file for write: " + tmp_path.string();
            return false;
        }
        const std::string text = value.dump(pretty, 2);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out.good()) {
            if (error_out)
                *error_out = "write failed for temp file: " + tmp_path.string();
            std::error_code rm_ec;
            std::filesystem::remove(tmp_path, rm_ec);
            return false;
        }
    }

#ifdef _WIN32
    const std::wstring wtmp = tmp_path.wstring();
    const std::wstring wdst = path.wstring();
    if (MoveFileExW(wtmp.c_str(), wdst.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0) {
        return true;
    }
    const DWORD win_err = GetLastError();
    std::error_code rm_ec;
    std::filesystem::remove(tmp_path, rm_ec);
    if (error_out)
        *error_out = "atomic MoveFileExW failed (win32 error " + std::to_string(win_err) + ")";
    return false;
#else
    std::filesystem::rename(tmp_path, path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp_path, rm_ec);
        if (error_out)
            *error_out = "atomic rename failed: " + ec.message();
        return false;
    }
    return true;
#endif
}

} // namespace hoodwink
