/*
 * The ChessCpp plugin ABI, version 1.1: a C interface between chess_analyzerd
 * (the host) and evaluation/annotation plugins loaded with dlopen().
 *
 * Why C and not a C++ class? A C++ vtable, std::string or exception crossing
 * the boundary ties host and plugin to the same compiler, standard library
 * and flags. A C struct of function pointers with plain types is stable: a
 * plugin built years ago with another compiler (or written in C, Rust, Zig)
 * still loads.
 *
 * Versioning rules:
 *  - The entry point's *name* carries the major version
 *    (chess_plugin_entry_v1). A future incompatible ABI exports _v2; the host
 *    may look for both.
 *  - Within a major version, fields are only ever *appended*. struct_size
 *    tells the host how many fields this plugin knows about; the host never
 *    reads past it. Old plugins keep working with new hosts.
 *  - The host passes its own major version; the plugin returns NULL if it
 *    cannot serve it.
 *  - The *minor* version (abi_minor, since 1.1) counts the appended blocks.
 *    A plugin built for 1.0 has no abi_minor field at all: the host must
 *    read it (and every later field) only through CHESS_PLUGIN_HAS_FIELD.
 *    A plugin built for a newer minor than the host knows is fine: the host
 *    simply never looks past the fields it knows.
 *  - Never reorder, remove or retype a field, never change a field's
 *    meaning. That would be ABI 2 (chess_plugin_entry_v2).
 *
 * History (see docs/api/versioning.md):
 *  1.0  abi_major, struct_size, name, description, evaluate, annotate
 *  1.1  + abi_minor, version, explain
 *
 * Rules for plugins: functions must be thread-safe and must not throw (no
 * C++ exception may cross a C boundary), must not keep pointers to the
 * arguments after returning, and must not call exit().
 */
#ifndef CHESSCPP_PLUGIN_ABI_H
#define CHESSCPP_PLUGIN_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CHESS_PLUGIN_ABI_MAJOR 1u
#define CHESS_PLUGIN_ABI_MINOR 1u
#define CHESS_PLUGIN_ENTRY_SYMBOL "chess_plugin_entry_v1"
#define CHESS_PLUGIN_NO_SCORE INT32_MIN

typedef struct chess_plugin_v1 {
    uint32_t abi_major;   /* CHESS_PLUGIN_ABI_MAJOR the plugin was built for */
    uint32_t struct_size; /* sizeof(chess_plugin_v1) as the plugin saw it */
    const char* name;        /* short, unique: "material" */
    const char* description; /* one line for humans */

    /* Static evaluation of a position (FEN), in centipawns from White's point
       of view, or CHESS_PLUGIN_NO_SCORE. */
    int32_t (*evaluate)(const char* fen);

    /* Optional (may be NULL). A short comment on the move `move_uci` that led
       from `fen_before` to `fen_after`, written NUL-terminated into `out`
       (capacity `out_size`). Returns its length, or 0 for "no comment". */
    size_t (*annotate)(const char* fen_before, const char* move_uci, const char* fen_after, char* out, size_t out_size);

    /* ---- ABI 1.1: appended. Read only if CHESS_PLUGIN_HAS_FIELD says so. ---- */

    uint32_t abi_minor;  /* CHESS_PLUGIN_ABI_MINOR the plugin was built for */
    const char* version; /* optional (may be NULL): the plugin's own version, "2.1.0" */

    /* Optional (may be NULL). One line explaining evaluate(fen) for humans
       ("White is up a knight"), written like annotate's `out`. Returns its
       length, or 0 for "nothing to say". */
    size_t (*explain)(const char* fen, char* out, size_t out_size);
} chess_plugin_v1;

/* Does the plugin's struct (whose size is p->struct_size) contain `field`?
   Every field after `annotate` must be read through this check. */
#define CHESS_PLUGIN_HAS_FIELD(p, field)     ((p)->struct_size >= offsetof(chess_plugin_v1, field) + sizeof((p)->field))

/* The one symbol a plugin exports. */
typedef const chess_plugin_v1* (*chess_plugin_entry_fn)(uint32_t host_abi_major);

#if defined(_WIN32)
#define CHESS_PLUGIN_EXPORT __declspec(dllexport)
#else
#define CHESS_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
}
#endif

#endif /* CHESSCPP_PLUGIN_ABI_H */
