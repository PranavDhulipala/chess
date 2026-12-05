/*
 * "center" plugin: a tiny positional term. Pieces on the four central
 * squares (d4 e4 d5 e5) score 20, on the ring around them (c3-f6) 5.
 * It has no annotate function (NULL): the field is optional.
 */
#include <stddef.h>

#include "daemon/plugin_abi.h"

static int square_bonus(int file, int rank) {
    if (file >= 3 && file <= 4 && rank >= 3 && rank <= 4) return 20;
    if (file >= 2 && file <= 5 && rank >= 2 && rank <= 5) return 5;
    return 0;
}

static int32_t evaluate(const char* fen) {
    if (!fen || !*fen) return CHESS_PLUGIN_NO_SCORE;
    int score = 0;
    int file = 0, rank = 7; /* FEN starts at a8 */
    for (const char* p = fen; *p && *p != ' '; ++p) {
        const char c = *p;
        if (c == '/') {
            --rank;
            file = 0;
        } else if (c >= '1' && c <= '8') {
            file += c - '0';
        } else {
            if (file > 7 || rank < 0) return CHESS_PLUGIN_NO_SCORE; /* malformed */
            const int bonus = square_bonus(file, rank);
            score += (c >= 'A' && c <= 'Z') ? bonus : -bonus;
            ++file;
        }
    }
    return score;
}

/* Designated initialisers: fields this plugin doesn't set (annotate, the 1.1
   explain) are zero, and a recompile against a newer header still compiles. */
static const chess_plugin_v1 plugin = {
    .abi_major = CHESS_PLUGIN_ABI_MAJOR,
    .struct_size = sizeof(chess_plugin_v1),
    .name = "center",
    .description = "central control: pieces on d4/e4/d5/e5 and around them",
    .evaluate = evaluate,
    .annotate = NULL,
    .abi_minor = CHESS_PLUGIN_ABI_MINOR,
};

CHESS_PLUGIN_EXPORT const chess_plugin_v1* chess_plugin_entry_v1(uint32_t host_abi_major) {
    return host_abi_major == CHESS_PLUGIN_ABI_MAJOR ? &plugin : NULL;
}
