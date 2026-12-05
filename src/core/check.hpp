#pragma once
// CHESS_CHECK(condition, message): a precondition that stays on in Release.
//
// Use it at API boundaries where a broken precondition would otherwise turn
// into undefined behaviour far away (an index out of range, a move that is
// not legal here). On failure it prints the condition and where it failed to
// stderr and calls std::abort(): a crash you can debug, not silent memory
// corruption. Keep checks cheap; never put one in the move generator's inner
// loop. Death tests (tests/robustness_tests.cpp) prove the checks fire.

#include <source_location>

#include "core/export.hpp"

namespace chess {

// Prints "check failed: <expr> (<message>) at <file>:<line> in <function>"
// to stderr, then aborts. Never returns.
[[noreturn]] CHESS_CORE_API void check_failed(const char* expr, const char* message,
                                              std::source_location where = std::source_location::current());

}  // namespace chess

#define CHESS_CHECK(cond, message) ((cond) ? static_cast<void>(0) : ::chess::check_failed(#cond, message))
