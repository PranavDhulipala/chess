# Track 11: compiler and linker hardening, for every target defined after this.
#
#   cmake --preset linux-gcc -DCHESSCPP_HARDEN=ON     then tools/check-hardening.sh
#
# What each flag buys (see course/track11.md):
#   GCC / Clang
#     -fstack-protector-strong   canary before the return address of functions with arrays/addresses taken
#     -fstack-clash-protection   probe each page of big stack allocations (no jumping over the guard page)
#     -D_FORTIFY_SOURCE=3        memcpy/strcpy/read/... checked against the object size the compiler knows
#                                (needs optimisation, so not in Debug; 3 = also dynamic sizes, GCC 12+)
#     -D_GLIBCXX_ASSERTIONS      bounds checks in std::vector::operator[], std::span, ... (cheap)
#     PIE (-fPIE -pie)           the executable is relocatable: ASLR applies to it too
#     -z relro -z now            relocations resolved at start-up, then the GOT is made read-only
#     -z noexecstack             no executable stack
#     -fcf-protection=full       x86 CET: IBT (endbr64 landing pads) + shadow-stack compatibility
#     -mbranch-protection=standard   the AArch64 equivalent (PAC + BTI)
#   MSVC
#     /GS                        stack cookies (on by default; made explicit)
#     /guard:cf                  Control Flow Guard: indirect calls checked against a bitmap of valid targets
#     /DYNAMICBASE /HIGHENTROPYVA  ASLR with 64-bit entropy
#     /NXCOMPAT                  DEP
#     /CETCOMPAT                 compatible with the CET shadow stack

option(CHESSCPP_HARDEN "Build with hardening flags (stack protector, FORTIFY_SOURCE, PIE, RELRO, CFG/CET)" OFF)

if(CHESSCPP_HARDEN)
    if(MSVC)
        add_compile_options(/GS /guard:cf)
        add_link_options(/guard:cf /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT)
    else()
        include(CheckPIESupported)
        check_pie_supported(LANGUAGES CXX)
        set(CMAKE_POSITION_INDEPENDENT_CODE ON)

        add_compile_options(-fstack-protector-strong -fstack-clash-protection -D_GLIBCXX_ASSERTIONS)
        # Ubuntu's GCC already defines _FORTIFY_SOURCE: undefine first to set our level without a warning.
        add_compile_options("$<$<NOT:$<CONFIG:Debug>>:-U_FORTIFY_SOURCE;-D_FORTIFY_SOURCE=3>")

        if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
            add_compile_options(-fcf-protection=full)
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
            add_compile_options(-mbranch-protection=standard)
        endif()
        if(NOT APPLE)
            add_link_options(-Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
        endif()
    endif()
    message(STATUS "CHESSCPP_HARDEN: hardening flags on")
endif()
