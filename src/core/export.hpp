#pragma once
// CHESS_CORE_API marks what chess_core exports when it is a shared library
// (chess_core.dll / libchess_core.so). Put it on every class and free
// function in a core header that other code calls.
//
//   static build (the default):  nothing to do, the macro is empty
//   Windows DLL:                 __declspec(dllexport) while compiling the
//                                DLL, __declspec(dllimport) for its users
//   Linux / macOS .so:           the library is compiled with
//                                -fvisibility=hidden, so only symbols marked
//                                visibility("default") are exported
//
// CMake defines CHESS_CORE_STATIC for static builds (PUBLIC: users see it
// too) and chess_core_EXPORTS while compiling the shared library itself (its
// DEFINE_SYMBOL, PRIVATE). See course/track03.md, step 1.

// BEGIN SOLUTION(track3): Define CHESS_CORE_API for static builds, Windows DLLs (export vs import) and ELF visibility.
#if defined(CHESS_CORE_STATIC)
#    define CHESS_CORE_API
#elif defined(_WIN32)
#    if defined(chess_core_EXPORTS)
#        define CHESS_CORE_API __declspec(dllexport)
#    else
#        define CHESS_CORE_API __declspec(dllimport)
#    endif
#elif defined(__GNUC__)
#    define CHESS_CORE_API __attribute__((visibility("default")))
#else
#    define CHESS_CORE_API
#endif
// STUB #define CHESS_CORE_API
// END SOLUTION

// MSVC warning C4251 ("class 'std::vector<...>' needs to have dll-interface
// to be used by clients of class 'chess::Game'") fires for every exported
// class with std:: members. It is a real ABI warning: the DLL and its users
// must be built with the same compiler, standard library and settings
// (Debug vs Release!), because std::vector's layout is compiled into both.
// We accept that rule for chess_core (track 3 lab: std:: types across a DLL
// boundary) and silence the warning in DLL builds only.
#if defined(_MSC_VER) && !defined(CHESS_CORE_STATIC)
#    pragma warning(disable : 4251)
#endif

// Explicit template instantiations (Position::generate<GenType>) are not
// covered by CHESS_CORE_API on their class: on Windows the definition in the
// .cpp needs dllexport and the "extern template" declaration in the header
// dllimport. ELF needs nothing: they get the class's default visibility.
#if defined(_WIN32) && !defined(CHESS_CORE_STATIC)
#    if defined(chess_core_EXPORTS)
#        define CHESS_CORE_TEMPLATE_EXPORT __declspec(dllexport)
#        define CHESS_CORE_TEMPLATE_IMPORT
#    else
#        define CHESS_CORE_TEMPLATE_EXPORT
#        define CHESS_CORE_TEMPLATE_IMPORT __declspec(dllimport)
#    endif
#else
#    define CHESS_CORE_TEMPLATE_EXPORT
#    define CHESS_CORE_TEMPLATE_IMPORT
#endif
