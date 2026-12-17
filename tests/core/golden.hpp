/**
 * @file golden.hpp
 * @brief Golden-file (snapshot) testing: compare a program's text output
 *        with a file checked into tests/core/golden/.
 *
 * When the output changes on purpose, regenerate the files and review the
 * diff in git like any other change:
 *
 *   CHESS_UPDATE_GOLDEN=1 ctest --preset local -R Golden
 *   git diff tests/core/golden
 *
 * Line endings are normalised: git may check the files out with CRLF on
 * Windows (core.autocrlf), but the output we compare is always LF.
 */
#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#ifndef CHESS_GOLDEN_DIR
#error "CHESS_GOLDEN_DIR must be defined by the build (see CMakeLists.txt)"
#endif

namespace chess::test {

/**
 * @brief Removes every carriage return, so CRLF and LF text compare equal.
 * @param text The text.
 * @return The text without '\r'.
 */
inline std::string normalise_newlines(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text)
        if (c != '\r') out += c;
    return out;
}

/**
 * @brief Compares text with a golden file, for EXPECT_TRUE / ASSERT_TRUE.
 * @param name The file's name in CHESS_GOLDEN_DIR (tests/core/golden/).
 * @param actual_text The output to check.
 * @return Success if they match (newlines normalised); otherwise a failure
 *         naming the first line that differs, or the missing file. With
 *         CHESS_UPDATE_GOLDEN set, writes `actual_text` to the file instead
 *         and always succeeds.
 */
inline ::testing::AssertionResult matches_golden(const std::string& name, std::string_view actual_text) {
    const std::filesystem::path path = std::filesystem::path(CHESS_GOLDEN_DIR) / name;
    const std::string actual = normalise_newlines(actual_text);

    if (std::getenv("CHESS_UPDATE_GOLDEN")) {
        std::ofstream(path, std::ios::binary) << actual;
        return ::testing::AssertionSuccess() << "updated " << path.string();
    }

    std::ifstream in(path, std::ios::binary);
    if (!in)
        return ::testing::AssertionFailure()
               << "missing golden file " << path.string() << " (run with CHESS_UPDATE_GOLDEN=1 to create it)";
    std::stringstream buffer;
    buffer << in.rdbuf();
    const std::string expected = normalise_newlines(buffer.str());
    if (expected == actual) return ::testing::AssertionSuccess();

    // Report the first line that differs: far more useful than two big blobs.
    std::istringstream e(expected), a(actual);
    std::string el, al;
    for (int line = 1;; ++line) {
        const bool more_e = static_cast<bool>(std::getline(e, el));
        const bool more_a = static_cast<bool>(std::getline(a, al));
        if (!more_e && !more_a) break;
        if (el != al || more_e != more_a)
            return ::testing::AssertionFailure()
                   << path.filename().string() << ":" << line << "\n  expected: " << (more_e ? el : "<end of file>")
                   << "\n  actual:   " << (more_a ? al : "<end of output>");
    }
    return ::testing::AssertionFailure() << path.filename().string() << " differs (trailing newline?)";
}

}  // namespace chess::test
