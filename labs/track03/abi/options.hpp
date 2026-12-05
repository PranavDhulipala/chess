#pragma once
// ABI lab: the public header of a small shared library, in two versions.
// Version 2 (ABI_V2) adds a member to EngineOptions. The *source* stays
// compatible (old code still compiles), the *binary* interface does not.

#if defined(_WIN32)
#    if defined(LAB_ABI_BUILDING)
#        define LAB_ABI_API __declspec(dllexport)
#    else
#        define LAB_ABI_API __declspec(dllimport)
#    endif
#else
#    define LAB_ABI_API __attribute__((visibility("default")))
#endif

// A plain struct passed by reference: its size and member offsets are
// compiled into *both* the library and every program that uses it.
struct EngineOptions {
    int depth = 10;
#if defined(ABI_V2)
    int threads = 1;  // new in version 2: multipv moves from offset 4 to offset 8
#endif
    int multipv = 1;
};

// The library reads the options the caller filled in.
LAB_ABI_API int library_reads_multipv(const EngineOptions& options);

// The same data behind a pointer to an implementation ("pimpl"). The class
// is one pointer wide in every version; only options.cpp knows the layout of
// Impl, and every access goes through functions compiled into the library.
// Adding members to Impl does not change the ABI.
class LAB_ABI_API StableOptions {
public:
    StableOptions();
    ~StableOptions();
    StableOptions(const StableOptions&) = delete;
    StableOptions& operator=(const StableOptions&) = delete;

    void set_multipv(int n);
    int multipv() const;

private:
    struct Impl;
    Impl* impl_;  // a raw pointer, not std::unique_ptr: no std:: type in the DLL interface
};
