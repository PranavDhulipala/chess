// ABI lab: a program compiled against the *version 1* header (no ABI_V2),
// running with the version 2 library. Expect the first line to be wrong.
#include <iostream>

#include "options.hpp"

int main() {
    // Put the struct inside a larger object so the library's out-of-bounds
    // read lands on our own memory (still undefined behaviour: run it under
    // AddressSanitizer and see).
    struct {
        EngineOptions options;
        int after = 42;
    } frame;
    frame.options.multipv = 3;
    std::cout << "plain struct: app set multipv = 3, library read " << library_reads_multipv(frame.options) << '\n';

    StableOptions stable;
    stable.set_multipv(3);
    std::cout << "pimpl:        app set multipv = 3, library read " << stable.multipv() << '\n';
    std::cout << "sizeof(EngineOptions) here = " << sizeof(EngineOptions) << " (the library thinks 12)\n";
}
