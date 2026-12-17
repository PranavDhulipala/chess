/**
 * @file json.hpp
 * @brief A small JSON reader for the app layer.
 *
 * chess_app has no Qt and no third-party dependencies, so the JSON it reads
 * (the language model's strategies, src/llm) goes through this: objects,
 * arrays, strings (with \uXXXX escapes, written back as UTF-8), numbers,
 * true/false/null. Reading only; nothing here writes JSON.
 *
 *   auto doc = parse_json(text);              // std::expected<Json, std::string>
 *   for (const Json& s : doc->items())        // an array's elements
 *       std::string fen = s["fen"].string();  // missing keys read as null
 */
#pragma once

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace chess {

/**
 * @brief A JSON value: null, a boolean, a number, a string, an array or an object.
 *
 * Reading never fails: asking for the wrong type gives a fallback, and a
 * missing member reads as null, so lookups can be chained.
 */
class Json {
public:
    using Array = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;  // keeps the file's order

    /** @brief A null value. */
    Json() = default;
    explicit Json(bool b) : value_(b) {}
    explicit Json(double d) : value_(d) {}
    explicit Json(std::string s) : value_(std::move(s)) {}
    explicit Json(Array a) : value_(std::move(a)) {}
    explicit Json(Object o) : value_(std::move(o)) {}

    /** @brief Whether the value is true or false. */
    bool is_bool() const { return std::holds_alternative<bool>(value_); }
    /** @brief Whether the value is a number. */
    bool is_number() const { return std::holds_alternative<double>(value_); }
    /** @brief Whether the value is a string. */
    bool is_string() const { return std::holds_alternative<std::string>(value_); }
    /** @brief Whether the value is an array. */
    bool is_array() const { return std::holds_alternative<Array>(value_); }
    /** @brief Whether the value is an object. */
    bool is_object() const { return std::holds_alternative<Object>(value_); }

    /**
     * @brief The boolean value.
     * @param fallback Returned if the value is not a boolean (or is missing).
     * @return The value or `fallback`.
     */
    bool boolean(bool fallback = false) const;
    /**
     * @brief The numeric value.
     * @param fallback Returned if the value is not a number (or is missing).
     * @return The value or `fallback`.
     */
    double number(double fallback = 0) const;
    /**
     * @brief The numeric value rounded to an int.
     * @param fallback Returned if the value is not a number (or is missing).
     * @return The value or `fallback`.
     */
    int integer(int fallback = 0) const;
    /**
     * @brief The string value.
     * @param fallback Returned if the value is not a string (or is missing).
     * @return The value or `fallback`.
     */
    std::string string(std::string fallback = {}) const;

    /** @brief An array's elements; empty for anything else. */
    const Array& items() const;
    /**
     * @brief An object's member.
     * @param key The member's name.
     * @return The member, or null if there is none (or this is not an object).
     */
    const Json& operator[](std::string_view key) const;
    /**
     * @brief Whether an object has a member.
     * @param key The member's name.
     * @return False also if this is not an object.
     */
    bool contains(std::string_view key) const;
    /** @brief An object's members, in the file's order; empty for anything else. */
    const Object& members() const;

private:
    std::variant<std::monostate, bool, double, std::string, Array, Object> value_;
};

/**
 * @brief Parses a JSON document.
 * @param text The JSON text.
 * @return The value, or an error naming the line and column of the problem.
 */
std::expected<Json, std::string> parse_json(std::string_view text);

}  // namespace chess
