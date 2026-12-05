/*
 * Plugins for the track 12 ABI-compatibility tests. Compiled three times:
 *
 *   -DABI_1_0     against the frozen 1.0 header (tests/plugins/plugin_abi_v1_0.h):
 *                 an "old" plugin that has never heard of abi_minor.
 *   -DABI_1_1     against today's header, filling every 1.1 field.
 *   -DABI_FUTURE  a plugin from the future (1.7): today's struct plus a field
 *                 this host does not know. The host must load it and ignore
 *                 the extra field.
 *
 * Each plugin puts its description at the very end of a readable page that
 * is followed by an inaccessible guard page. A host that reads even one byte
 * past struct_size crashes the test with SIGSEGV instead of silently reading
 * garbage: the test *proves* that the host honours struct_size.
 */
#define _GNU_SOURCE
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#if defined(ABI_1_0)
#include "plugins/plugin_abi_v1_0.h"
#define PLUGIN_EXPORT __attribute__((visibility("default")))
#else
#include "daemon/plugin_abi.h"
#define PLUGIN_EXPORT CHESS_PLUGIN_EXPORT
#endif

/* Copies `size` bytes to the end of a page followed by a PROT_NONE page and
   returns the copy (NULL if mmap fails). Never unmapped: the description must
   stay valid while the plugin is loaded, and the tests load it a few times. */
static const void* at_end_of_page(const void* src, size_t size) {
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    char* mem = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) return NULL;
    if (mprotect(mem + page, page, PROT_NONE) != 0) return NULL;
    char* dst = mem + page - size;
    memcpy(dst, src, size);
    return dst;
}

static int32_t evaluate(const char* fen) {
    (void)fen;
    return 42;
}

static size_t annotate(const char* fen_before, const char* move_uci, const char* fen_after, char* out, size_t out_size) {
    (void)fen_before;
    (void)fen_after;
    const int n = snprintf(out, out_size, "played %s", move_uci);
    if (n < 0) return 0;
    return (size_t)n < out_size ? (size_t)n : out_size - 1;
}

#if defined(ABI_1_0)

static const chess_plugin_v1* make(void) {
    /* Positional initialisation, the way 1.0 plugins were written. */
    static const chess_plugin_v1 plugin = {1u, sizeof(chess_plugin_v1), "old_1_0", "built against ABI 1.0", evaluate, annotate};
    return at_end_of_page(&plugin, sizeof plugin);
}

#elif defined(ABI_1_1) || defined(ABI_FUTURE)

static size_t explain(const char* fen, char* out, size_t out_size) {
    (void)fen;
    const int n = snprintf(out, out_size, "always 42");
    if (n < 0) return 0;
    return (size_t)n < out_size ? (size_t)n : out_size - 1;
}

#if defined(ABI_1_1)
typedef chess_plugin_v1 description_t;
#define PLUGIN_NAME "new_1_1"
#define PLUGIN_MINOR CHESS_PLUGIN_ABI_MINOR
#else
/* What the struct might look like at 1.7: 1.1 plus fields appended later. */
typedef struct {
    chess_plugin_v1 v1_1;
    int32_t (*evaluate_for_side)(const char* fen, int side); /* unknown to this host */
} description_t;
#define PLUGIN_NAME "future_1_7"
#define PLUGIN_MINOR 7u
#endif

static const chess_plugin_v1* make(void) {
    description_t d;
    memset(&d, 0, sizeof d);
    chess_plugin_v1* p = (chess_plugin_v1*)&d;
    p->abi_major = CHESS_PLUGIN_ABI_MAJOR;
    p->struct_size = (uint32_t)sizeof d; /* the size *this* plugin knows */
    p->name = PLUGIN_NAME;
    p->description = "track 12 ABI test plugin";
    p->evaluate = evaluate;
    p->annotate = annotate;
    p->abi_minor = PLUGIN_MINOR;
    p->version = "3.2.1";
    p->explain = explain;
    return at_end_of_page(&d, sizeof d);
}

#else
#error "define ABI_1_0, ABI_1_1 or ABI_FUTURE"
#endif

PLUGIN_EXPORT const chess_plugin_v1* chess_plugin_entry_v1(uint32_t host_abi_major) {
    static const chess_plugin_v1* plugin = NULL; /* the tests load from one thread */
    if (host_abi_major != 1u) return NULL;
    if (!plugin) plugin = make();
    return plugin;
}
