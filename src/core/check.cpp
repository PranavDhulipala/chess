#include "core/check.hpp"

#include <cstdio>
#include <cstdlib>

namespace chess {

void check_failed(const char* expr, const char* message, std::source_location where) {
    // BEGIN SOLUTION(track3): Report the failed check (expression, message, file:line, function) on stderr, then abort.
    // C stdio on purpose: after a broken precondition, the less machinery we
    // run before dying, the better. stderr is unbuffered; flush anyway.
    std::fprintf(stderr, "check failed: %s (%s) at %s:%u in %s\n", expr, message, where.file_name(),
                 static_cast<unsigned>(where.line()), where.function_name());
    std::fflush(stderr);
    std::abort();
    // STUB (void)expr, (void)message, (void)where;
    // STUB std::abort();
    // END SOLUTION
}

}  // namespace chess
