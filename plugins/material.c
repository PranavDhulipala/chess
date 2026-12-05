/*
 * "material" plugin: counts material (P=100 N=320 B=330 R=500 Q=900) and
 * comments on captures and promotions.
 *
 * Written in plain C on purpose: the host is C++23, the plugin isn't, and
 * they meet only at the C ABI in plugin_abi.h. Built with
 * -fvisibility=hidden, so the only exported symbol is the entry point
 * (check: nm -D --defined-only material.so).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daemon/plugin_abi.h"

static int piece_value(char c) {
    switch (c) {
        case 'P': case 'p': return 100;
        case 'N': case 'n': return 320;
        case 'B': case 'b': return 330;
        case 'R': case 'r': return 500;
        case 'Q': case 'q': return 900;
        default: return 0;
    }
}

static const char* piece_name(int value) {
    switch (value) {
        case 100: return "a pawn";
        case 320: return "a knight";
        case 330: return "a bishop";
        case 500: return "a rook";
        case 900: return "a queen";
        default: return "material";
    }
}

/* Material from White's view: walks the placement field (up to the first space). */
static int material(const char* fen, int* white_out, int* black_out) {
    int white = 0, black = 0;
    for (const char* p = fen; *p && *p != ' '; ++p) {
        if (*p >= 'A' && *p <= 'Z') white += piece_value(*p);
        else if (*p >= 'a' && *p <= 'z') black += piece_value(*p);
    }
    if (white_out) *white_out = white;
    if (black_out) *black_out = black;
    return white - black;
}

static int32_t evaluate(const char* fen) {
    if (!fen || !*fen) return CHESS_PLUGIN_NO_SCORE;
    return material(fen, NULL, NULL);
}

static size_t annotate(const char* fen_before, const char* move_uci, const char* fen_after, char* out, size_t out_size) {
    int wb, bb, wa, ba;
    material(fen_before, &wb, &bb);
    material(fen_after, &wa, &ba);
    /* The side to move in fen_before is the mover. */
    const char* side = strchr(fen_before, ' ');
    const int white_moved = side && side[1] == 'w';
    const int captured = white_moved ? bb - ba : wb - wa;
    const int gained = white_moved ? wa - wb : ba - bb;
    int n = 0;
    if (gained > 0 && strlen(move_uci) == 5) {
        n = snprintf(out, out_size, "promotes%s%s", captured > 0 ? " and captures " : "", captured > 0 ? piece_name(captured) : "");
    } else if (captured > 0) {
        n = snprintf(out, out_size, "captures %s", piece_name(captured));
    }
    if (n < 0) return 0;
    return (size_t)n < out_size ? (size_t)n : out_size - 1;
}

/* ABI 1.1: explains its evaluation in words. */
static size_t explain(const char* fen, char* out, size_t out_size) {
    int white = 0, black = 0;
    if (!fen || !*fen || out_size == 0) return 0;
    material(fen, &white, &black);
    const int diff = white - black;
    int n;
    if (diff == 0) {
        n = snprintf(out, out_size, "material is equal");
    } else {
        n = snprintf(out, out_size, "%s is up %d.%02d pawns", diff > 0 ? "White" : "Black", abs(diff) / 100, abs(diff) % 100);
    }
    if (n < 0) return 0;
    return (size_t)n < out_size ? (size_t)n : out_size - 1;
}

static const chess_plugin_v1 plugin = {
    .abi_major = CHESS_PLUGIN_ABI_MAJOR,
    .struct_size = sizeof(chess_plugin_v1),
    .name = "material",
    .description = "material balance in centipawns; notes captures and promotions",
    .evaluate = evaluate,
    .annotate = annotate,
    .abi_minor = CHESS_PLUGIN_ABI_MINOR,
    .version = "1.1.0",
    .explain = explain,
};

CHESS_PLUGIN_EXPORT const chess_plugin_v1* chess_plugin_entry_v1(uint32_t host_abi_major) {
    return host_abi_major == CHESS_PLUGIN_ABI_MAJOR ? &plugin : NULL;
}
