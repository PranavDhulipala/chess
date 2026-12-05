#pragma once
// A small JSON reader for the app layer (track 13). chess_app has no Qt and
// no third-party dependencies, so the data files it reads itself
// (scenarios.json, lessons.json for puzzle runs) go through this: objects,
// arrays, strings (with \uXXXX escapes, written back as UTF-8), numbers,
// true/false/null. Reading only; nothing here writes JSON.
//
//   auto doc = parse_json(text);              // std::expected<Json, std::string>
//   for (const Json& s : doc->items())        // an array's elements
//       std::string fen = s["fen"].string();  // missing keys read as null

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace chess {

class Json {
public:
    using Array = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;  // keeps the file's order

    Json() = default;
    explicit Json(bool b) : value_(b) {}
    explicit Json(double d) : value_(d) {}
    explicit Json(std::string s) : value_(std::move(s)) {}
    explicit Json(Array a) : value_(std::move(a)) {}
    explicit Json(Object o) : value_(std::move(o)) {}

    bool is_null() const { return std::holds_alternative<std::monostate>(value_); }
    bool is_bool() const { return std::holds_alternative<bool>(value_); }
    bool is_number() const { return std::holds_alternative<double>(value_); }
    bool is_string() const { return std::holds_alternative<std::string>(value_); }
    bool is_array() const { return std::holds_alternative<Array>(value_); }
    bool is_object() const { return std::holds_alternative<Object>(value_); }

    // The value, or `fallback` if it has another type (or is missing).
    bool boolean(bool fallback = false) const;
    double number(double fallback = 0) const;
    int integer(int fallback = 0) const;
    std::string string(std::string fallback = {}) const;

    // An array's elements (empty for anything else).
    const Array& items() const;
    // An object's member, or null if there is none (or this is not an object).
    const Json& operator[](std::string_view key) const;
    bool contains(std::string_view key) const;
    const Object& members() const;

private:
    std::variant<std::monostate, bool, double, std::string, Array, Object> value_;
};

// The error names the line and column of the problem.
std::expected<Json, std::string> parse_json(std::string_view text);

}  // namespace chess
