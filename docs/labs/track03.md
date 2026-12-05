# Track 3 labs: binaries, symbols, ODR and ABI

Each lab says what to run, what to look for, and asks a question. Write your
answers under **Notes** (a few sentences each, plus the command output that
convinced you). Reference observations from the solution build are given
where they help you check your setup, not to replace running it yourself.

Tools:

| | Windows (Developer PowerShell for VS) | Linux (WSL) |
|---|---|---|
| exported symbols of a shared lib | `dumpbin /exports chess_core.dll` | `nm -C -D --defined-only libchess_core.so` |
| all symbols of an object / static lib | `dumpbin /symbols chess_core.lib` | `nm -C libchess_core.a` |
| what a program loads | `dumpbin /dependents chess_perft.exe` | `ldd chess_perft`, `readelf -d` |
| undecorate a name | `undname ?from_fen@Position@chess@@...` | `c++filt _ZN5chess8Position8from_fenE...` |
| sections, headers | `dumpbin /headers` | `objdump -h`, `readelf -S` |
| link map | `/MAP` linker flag | `-Wl,-Map=out.map` |

---

## 1. Read the binaries: exports and visibility

Build the shared library: `cmake --preset vs2022-shared` then
`cmake --build --preset vs2022-shared` (Windows) or `linux-gcc-shared` (WSL).

1. List the exports. Every function and class marked `CHESS_CORE_API` should
   be there, and nothing from an anonymous namespace (`rights_lost`,
   `fields_of`, ...).
2. Linux only: rebuild with `-DCMAKE_CXX_VISIBILITY_PRESET=default` (or
   delete the `CXX_VISIBILITY_PRESET hidden` line) and count again:
   `nm -C -D --defined-only libchess_core.so | wc -l`. What else became
   visible, and why does that matter (load time, symbol interposition, what
   users can start depending on)?
3. Windows only: remove `CHESS_CORE_API` from `class Position`. Which error
   do you get, from which tool, in which target? (Hint: the DLL still builds.)
4. Why does `export.hpp` turn off warning C4251 for DLL builds, and what rule
   does that put on everyone who uses `chess_core.dll`?

Reference: `dumpbin /exports` on the solution DLL (MSVC 19.34, Release) lists 55 names, all in
`chess::`, including the compiler-generated copy/move members of `Position`
and `Game` (exporting a class exports all its members).

**Notes:**

## 2. Compiler errors vs linker errors

Produce each of these on purpose, copy the first line of the message, and say
which tool reported it (compiler or linker) and why it could not be the other.

1. Call a function that is declared nowhere.
2. Remove `src/core/check.cpp` from `chess_core` in `CMakeLists.txt` (missing
   definition).
3. Copy the body of `square_name` into `notation.cpp` as a second, non-inline
   definition (duplicate symbol). Then make both `inline`: why does the error
   go away, and what new danger appeared (see lab 4)?
4. `std::vector<std::unique_ptr<int>> v; auto w = v;`: read the template
   error from the *bottom* up and find the line in *your* code.

**Notes:**

## 3. Link map: what ends up in the program

Add a map file to `chess_perft`:

```cmake
if(MSVC)
    target_link_options(chess_perft PRIVATE /MAP)
else()
    target_link_options(chess_perft PRIVATE -Wl,-Map=chess_perft.map)
endif()
```

Which object files from the static `chess_core` were pulled in? `game.obj`
is not needed by `chess_perft`: is it in the map? Explain how a linker picks
members out of a static library, and why link *order* matters for GNU ld.

**Notes:**

## 4. ODR violation

Configure with `-DCHESSCPP_BUILD_LABS=ON`, then run `lab_odr` and
`lab_odr_swapped`, in both Release and Debug.

`rules_a.cpp` and `rules_b.cpp` each define `inline int piece_value(char)`,
with different bodies. That breaks the One Definition Rule: the program is
ill-formed, *no diagnostic required*.

1. Fill in the table and explain every number.

   | build | `lab_odr` (a, b) | `lab_odr_swapped` (a, b) |
   |---|---|---|
   | Debug | | |
   | Release | | |

   (Hint: in Debug nothing is inlined, so both callers use the one copy the
   linker kept, the first one it saw. In Release each call may be inlined
   with its *own* file's body.)
2. Which tools could have caught it? Try GCC with `-flto` (`-Wodr`), and
   look up ASan's `detect_odr_violation` (for globals).
3. How do ODR violations happen in real projects? (Two versions of one
   header, a macro that changes a class, a header-only library vendored
   twice.)

**Notes:**

## 5. ABI break and pimpl

Run `lab_abi_app` (in `labs/track03/bin`, or `bin/Release` on Windows).

`lab_abi_v2` is built with `ABI_V2`, so its `EngineOptions` has three ints;
`lab_abi_app` was built without, so its `EngineOptions` has two.

1. Why does the library read `42` and not `3`? Draw both layouts with offsets.
2. Why does `StableOptions` (pimpl) still work? What does pimpl cost (an
   allocation, an indirection, no inlining of accessors)?
3. List what else breaks ABI without breaking the source: reordering
   members, adding a virtual function, changing a default argument (trick
   question: what happens?), changing an inline function's body, changing
   `std::string`'s implementation (`_GLIBCXX_USE_CXX11_ABI`), Debug vs
   Release `std::vector` on MSVC.
4. Build `lab_abi_app` with `-DCHESSCPP_SANITIZERS=address` in WSL. What does
   ASan report?
5. Explain the GoogleTest note in `CMakeLists.txt` (`chess_test(... GMOCK)`):
   vcpkg's `gmock.dll` contains its own copy of GoogleTest. Linking
   `gtest_main` *and* `gmock` gave a test program that found **0 tests**.
   Why? (Two copies of a singleton, one per DLL.)

**Notes:**

## 6. Sanitizers and fuzzing (WSL)

1. `cmake --preset linux-gcc-asan`, build, `ctest --preset linux-gcc-asan`.
   Then plant a bug: make `Position::at` read `board_[s + 1]` and watch which
   tests fail and what ASan says. (Hint: `std::array` is not bounds-checked;
   try `-D_GLIBCXX_ASSERTIONS` too.)
2. `linux-gcc-tsan`: run `engine_tests`. Remove a lock in
   `BlockingQueue::pop` and read the race report: two stacks, one write, one
   read.
3. `linux-clang-fuzz`: comment out the en passant block in
   `check_position`, move `fuzz/corpus/regressions` out of the way, and run
   `build/linux-clang-fuzz/fuzz/chess_fuzz /tmp/corpus fuzz/corpus`. How long
   until it finds the "pawn captures its own king" bug? Minimise the crash
   with `-minimize_crash=1 -runs=10000 crash-...`.

**Notes:**
