#pragma once
// Bounded, checked parsing: the helpers every input boundary should use.
//
// Untrusted input lies about sizes. A length field says 4 GB, a count field
// times an element size wraps around to 16, a JSON document nests 100 000
// arrays deep and the recursive parser runs out of stack. Each helper here
// turns one of those into an error value instead of undefined behaviour:
//
//   checked_add / checked_mul   integer arithmetic that reports overflow
//   parse_uint                  a decimal number with an upper bound
//   ByteReader                  big-endian fields and length-prefixed blobs
//                               from a byte span, never past the end
//   DepthLimit / DepthGuard     a nesting counter for recursive parsers
//   is_printable_ascii          for text protocols: no NULs, no escapes
//
// No dependencies, no allocation (except where a std::string is returned).

#include <charconv>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace chess::security {

// ---------------------------------------------------------------------------
// Checked arithmetic. std::nullopt means "the true result does not fit in T".
// Signed overflow is undefined behaviour, so we must test *before* computing.
// ---------------------------------------------------------------------------
template <std::integral T>
constexpr std::optional<T> checked_add(T a, T b) {
    // BEGIN SOLUTION(track11): Return a + b, or std::nullopt if it would overflow (test before you add: signed overflow is UB).
    if constexpr (std::is_signed_v<T>) {
        if (b > 0 && a > std::numeric_limits<T>::max() - b) return std::nullopt;
        if (b < 0 && a < std::numeric_limits<T>::min() - b) return std::nullopt;
    } else {
        if (a > std::numeric_limits<T>::max() - b) return std::nullopt;
    }
    return static_cast<T>(a + b);
    // STUB return static_cast<T>(a + b);
    // END SOLUTION
}

template <std::integral T>
constexpr std::optional<T> checked_mul(T a, T b) {
    // BEGIN SOLUTION(track11): Return a * b, or std::nullopt if it would overflow (mind the signs, and min() * -1).
    if (a == 0 || b == 0) return T{0};
    constexpr T max = std::numeric_limits<T>::max();
    constexpr T min = std::numeric_limits<T>::min();
    if constexpr (std::is_signed_v<T>) {
        if (a > 0) {
            if (b > 0 ? a > max / b : b < min / a) return std::nullopt;
        } else {
            if (b > 0 ? a < min / b : b < max / a) return std::nullopt;
        }
    } else {
        if (a > max / b) return std::nullopt;
    }
    return static_cast<T>(a * b);
    // STUB return static_cast<T>(a * b);
    // END SOLUTION
}

// A non-negative decimal integer in [0, max]: digits only (no sign, no
// spaces, no "0x"), at least one digit.
template <std::unsigned_integral T>
constexpr std::optional<T> parse_uint(std::string_view text, T max = std::numeric_limits<T>::max()) {
    if (text.empty()) return std::nullopt;
    T value = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size() || value > max) return std::nullopt;
    return value;
}

// Printable ASCII (space to '~', and tab if allowed) and nothing else: no
// NUL, no control characters, no bytes >= 0x80. Good for line protocols such
// as UCI and the daemon's, where a stray '\0' or '\x1b' has no business.
constexpr bool is_printable_ascii(std::string_view s, bool allow_tab = false) {
    for (const char c : s) {
        if ((c < ' ' || c > '~') && !(allow_tab && c == '\t')) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// ByteReader: reads fields from untrusted bytes, never past the end.
// Every read either succeeds completely or returns an error and consumes
// nothing, so a failed parse leaves the reader where it was.
// ---------------------------------------------------------------------------
enum class ReadError {
    Truncated,  // fewer bytes left than the field needs
    TooLong,    // a length field larger than the caller's limit
};
std::string_view to_string(ReadError e);

class ByteReader {
public:
    explicit ByteReader(std::span<const std::byte> data) : data_(data) {}
    explicit ByteReader(std::string_view text)
        : data_(reinterpret_cast<const std::byte*>(text.data()), text.size()) {}

    std::size_t remaining() const { return data_.size() - pos_; }
    std::size_t position() const { return pos_; }
    bool empty() const { return remaining() == 0; }

    std::expected<std::uint8_t, ReadError> u8();
    std::expected<std::uint16_t, ReadError> u16be();
    std::expected<std::uint32_t, ReadError> u32be();

    // Exactly `n` bytes.
    std::expected<std::span<const std::byte>, ReadError> bytes(std::size_t n);

    // A length-prefixed field: a big-endian length of `prefix_bytes` (1, 2 or
    // 4) bytes, then that many bytes. The length is untrusted: it must be at
    // most `max_len` *and* fit in what is left.
    std::expected<std::span<const std::byte>, ReadError> length_prefixed(int prefix_bytes, std::size_t max_len);

private:
    std::span<const std::byte> data_;
    std::size_t pos_ = 0;
};

// ---------------------------------------------------------------------------
// Nesting limits for recursive parsers. Each recursive call holds a guard;
// when the guard can't be taken the input is too deep, and the parser
// returns an error long before the stack would overflow.
//
//   DepthLimit depth(64);
//   Result parse_value(...) {
//       DepthGuard guard(depth);
//       if (!guard) return error("nested too deeply");
//       ...
// ---------------------------------------------------------------------------
class DepthLimit {
public:
    explicit DepthLimit(int max_depth) : max_(max_depth) {}
    int depth() const { return depth_; }
    int max() const { return max_; }

private:
    friend class DepthGuard;
    int depth_ = 0;
    int max_;
};

class DepthGuard {
public:
    explicit DepthGuard(DepthLimit& limit) : limit_(limit), ok_(limit.depth_ < limit.max_) {
        if (ok_) ++limit_.depth_;
    }
    ~DepthGuard() {
        if (ok_) --limit_.depth_;
    }
    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;
    explicit operator bool() const { return ok_; }

private:
    DepthLimit& limit_;
    bool ok_;
};

// The deepest nesting of `open`/`close` pairs in `text`, stopping early (and
// returning std::nullopt) as soon as it exceeds `max_depth` or a `close` has
// no `open`. A cheap pre-check before handing text to a recursive parser.
std::optional<int> nesting_depth(std::string_view text, char open, char close, int max_depth);

// The same for JSON: objects and arrays together, brackets inside strings
// (with their escapes) ignored. std::nullopt past max_depth or on a stray close.
std::optional<int> json_nesting_depth(std::string_view text, int max_depth);

}  // namespace chess::security
