/**
 * @file json.cpp
 * @brief A recursive-descent JSON parser and the Json accessors.
 */
#include "app/json.hpp"

#include <charconv>
#include <cmath>
#include <format>


namespace chess {

bool Json::boolean(bool fallback) const { return is_bool() ? std::get<bool>(value_) : fallback; }
double Json::number(double fallback) const { return is_number() ? std::get<double>(value_) : fallback; }
int Json::integer(int fallback) const {
    return is_number() ? static_cast<int>(std::lround(std::get<double>(value_))) : fallback;
}
std::string Json::string(std::string fallback) const {
    return is_string() ? std::get<std::string>(value_) : std::move(fallback);
}

const Json::Array& Json::items() const {
    static const Array empty;
    return is_array() ? std::get<Array>(value_) : empty;
}

const Json::Object& Json::members() const {
    static const Object empty;
    return is_object() ? std::get<Object>(value_) : empty;
}

const Json& Json::operator[](std::string_view key) const {
    static const Json null;
    for (const auto& [k, v] : members())
        if (k == key) return v;
    return null;
}

bool Json::contains(std::string_view key) const {
    for (const auto& [k, v] : members())
        if (k == key) return true;
    return false;
}

namespace {

// Recursive descent over the text; every error carries the position.
class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    std::expected<Json, std::string> document() {
        auto v = value(0);
        if (!v) return v;
        skip_space();
        if (pos_ != text_.size()) return fail("unexpected text after the value");
        return v;
    }

private:
    static constexpr int MaxDepth = 64;  // a hostile file can't overflow the stack

    std::unexpected<std::string> fail(std::string_view what) const {
        std::size_t line = 1, column = 1;
        for (std::size_t i = 0; i < pos_ && i < text_.size(); ++i) {
            if (text_[i] == '\n') ++line, column = 1;
            else ++column;
        }
        return std::unexpected(std::format("JSON line {} column {}: {}", line, column, what));
    }

    void skip_space() {
        while (pos_ < text_.size() && (text_[pos_] == ' ' || text_[pos_] == '\t' || text_[pos_] == '\n' || text_[pos_] == '\r'))
            ++pos_;
    }

    bool literal(std::string_view word) {
        if (text_.substr(pos_, word.size()) != word) return false;
        pos_ += word.size();
        return true;
    }

    std::expected<Json, std::string> value(int depth) {
        if (depth > MaxDepth) return fail("nested too deeply");
        skip_space();
        if (pos_ >= text_.size()) return fail("unexpected end");
        const char c = text_[pos_];
        if (c == '{') return object(depth);
        if (c == '[') return array(depth);
        if (c == '"') {
            auto s = string();
            if (!s) return std::unexpected(s.error());
            return Json(std::move(*s));
        }
        if (literal("true")) return Json(true);
        if (literal("false")) return Json(false);
        if (literal("null")) return Json();
        if (c == '-' || (c >= '0' && c <= '9')) return number();
        return fail(std::format("unexpected character '{}'", c));
    }

    std::expected<Json, std::string> number() {
        const std::size_t start = pos_;
        while (pos_ < text_.size() && std::string_view("+-0123456789.eE").find(text_[pos_]) != std::string_view::npos) ++pos_;
        double d = 0;
        const auto [end, ec] = std::from_chars(text_.data() + start, text_.data() + pos_, d);
        if (ec != std::errc{} || end != text_.data() + pos_) {
            pos_ = start;
            return fail("bad number");
        }
        return Json(d);
    }

    static void append_utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    std::expected<unsigned, std::string> hex4() {
        if (pos_ + 4 > text_.size()) return fail("short \\u escape");
        unsigned v = 0;
        const auto [end, ec] = std::from_chars(text_.data() + pos_, text_.data() + pos_ + 4, v, 16);
        if (ec != std::errc{} || end != text_.data() + pos_ + 4) return fail("bad \\u escape");
        pos_ += 4;
        return v;
    }

    std::expected<std::string, std::string> string() {
        ++pos_;  // the opening quote
        std::string out;
        while (pos_ < text_.size()) {
            const char c = text_[pos_++];
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20) return fail("control character in a string");
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= text_.size()) break;
            switch (const char e = text_[pos_++]) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    auto cp = hex4();
                    if (!cp) return std::unexpected(cp.error());
                    unsigned code = *cp;
                    if (code >= 0xD800 && code < 0xDC00 && literal("\\u")) {  // a surrogate pair
                        auto low = hex4();
                        if (!low) return std::unexpected(low.error());
                        if (*low < 0xDC00 || *low >= 0xE000) return fail("bad surrogate pair");
                        code = 0x10000 + ((code - 0xD800) << 10) + (*low - 0xDC00);
                    }
                    append_utf8(out, code);
                    break;
                }
                default: return fail(std::format("bad escape '\\{}'", e));
            }
        }
        return fail("unterminated string");
    }

    std::expected<Json, std::string> array(int depth) {
        ++pos_;
        Json::Array out;
        skip_space();
        if (pos_ < text_.size() && text_[pos_] == ']') return ++pos_, Json(std::move(out));
        for (;;) {
            auto v = value(depth + 1);
            if (!v) return v;
            out.push_back(std::move(*v));
            skip_space();
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == ']') return ++pos_, Json(std::move(out));
            return fail("expected ',' or ']'");
        }
    }

    std::expected<Json, std::string> object(int depth) {
        ++pos_;
        Json::Object out;
        skip_space();
        if (pos_ < text_.size() && text_[pos_] == '}') return ++pos_, Json(std::move(out));
        for (;;) {
            skip_space();
            if (pos_ >= text_.size() || text_[pos_] != '"') return fail("expected a key");
            auto key = string();
            if (!key) return std::unexpected(key.error());
            skip_space();
            if (pos_ >= text_.size() || text_[pos_] != ':') return fail("expected ':'");
            ++pos_;
            auto v = value(depth + 1);
            if (!v) return v;
            out.emplace_back(std::move(*key), std::move(*v));
            skip_space();
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == '}') return ++pos_, Json(std::move(out));
            return fail("expected ',' or '}'");
        }
    }

    std::string_view text_;
    std::size_t pos_ = 0;
};

}  // namespace

std::expected<Json, std::string> parse_json(std::string_view text) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);  // a UTF-8 byte order mark
    return Parser(text).document();
}

}  // namespace chess
