/*
 * Broken plugins for the track 6 tests. Compiled twice:
 *   -DFUTURE_ABI : claims ABI major 99 (the host must refuse it)
 *   -DNO_ENTRY   : exports nothing the host looks for
 */
#include <stddef.h>

#include "daemon/plugin_abi.h"

static int32_t evaluate(const char* fen) {
    (void)fen;
    return 0;
}

#if defined(FUTURE_ABI)
static const chess_plugin_v1 plugin = {
    .abi_major = 99u, .struct_size = sizeof(chess_plugin_v1), .name = "future", .description = "built for ABI 99", .evaluate = evaluate};
CHESS_PLUGIN_EXPORT const chess_plugin_v1* chess_plugin_entry_v1(uint32_t host_abi_major) {
    (void)host_abi_major;
    return &plugin; /* wrongly ignores the host's version: the host must still check */
}
#elif defined(NO_ENTRY)
CHESS_PLUGIN_EXPORT int32_t some_other_function(const char* fen) { return evaluate(fen); }
#else
#error "define FUTURE_ABI or NO_ENTRY"
#endif
