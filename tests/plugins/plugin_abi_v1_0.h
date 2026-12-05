/*
 * FROZEN: src/daemon/plugin_abi.h as it was at plugin ABI 1.0 (comments
 * shortened). Never edit this file: it stands for every plugin compiled
 * before 1.1 existed that is still out there. The track 12 tests build a
 * plugin against it and load it into today's host, and check at compile time
 * that 1.1 kept the 1.0 layout (tests/api/plugin_abi_tests.cpp).
 */
#ifndef CHESSCPP_PLUGIN_ABI_V1_0_H
#define CHESSCPP_PLUGIN_ABI_V1_0_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct chess_plugin_v1 {
    uint32_t abi_major;
    uint32_t struct_size;
    const char* name;
    const char* description;
    int32_t (*evaluate)(const char* fen);
    size_t (*annotate)(const char* fen_before, const char* move_uci, const char* fen_after, char* out, size_t out_size);
} chess_plugin_v1;

typedef const chess_plugin_v1* (*chess_plugin_entry_fn)(uint32_t host_abi_major);

#ifdef __cplusplus
}
#endif

#endif /* CHESSCPP_PLUGIN_ABI_V1_0_H */
