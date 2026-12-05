# Track 11: security. chess_security has no dependencies (like chess_core),
# so every layer may use it: the engine launcher (sandbox, input limits), the
# daemon (protocol validation), the apps (crash handler), the server (TLS,
# secrets) when it lands.
#
#   bounded.*        checked arithmetic, ByteReader, depth limits
#   secrets.*        secure_zero, Secret, load_secret ($NAME / $NAME_FILE)
#   sandbox.*        Linux: capabilities, no_new_privs, seccomp-bpf, namespaces
#   crash_handler.*  opt-in crash reports (Linux: signal handler; Windows: minidump)
#   tls_config.*     chess_tls (optional, needs OpenSSL): hardened SSL_CTX setup

add_library(chess_security
    bounded.cpp
    secrets.cpp
    sandbox.cpp
    crash_handler.cpp
)
target_include_directories(chess_security PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(chess_security PUBLIC chess_warnings)
if(WIN32)
    target_link_libraries(chess_security PRIVATE dbghelp)  # MiniDumpWriteDump
endif()

# chess_tls: only with OpenSSL (vcpkg: openssl; Ubuntu: libssl-dev).
find_package(OpenSSL QUIET)
if(OpenSSL_FOUND)
    add_library(chess_tls tls_config.cpp)
    target_link_libraries(chess_tls PUBLIC chess_security PRIVATE OpenSSL::SSL OpenSSL::Crypto)
    target_compile_definitions(chess_tls PUBLIC CHESSCPP_HAS_TLS=1)
else()
    message(STATUS "OpenSSL not found: skipping chess_tls and the TLS tests "
                   "(vcpkg install openssl, or apt install libssl-dev)")
endif()

# ---------------------------------------------------------------------------
# Tests (chess_test() is defined in the top-level CMakeLists.txt).
# ---------------------------------------------------------------------------
# security_probe: a small program the tests run as a child, sandboxed or not,
# or crash on purpose to test the crash handler.
add_executable(security_probe ${PROJECT_SOURCE_DIR}/tests/security_probe.cpp)
target_link_libraries(security_probe PRIVATE chess_security)

chess_test(security_tests track11
    ${PROJECT_SOURCE_DIR}/tests/security_tests.cpp
    ${PROJECT_SOURCE_DIR}/tests/sandbox_tests.cpp)
target_link_libraries(security_tests PRIVATE chess_security)
add_dependencies(security_tests security_probe)
target_compile_definitions(security_tests PRIVATE
    CHESSCPP_SECURITY_PROBE="$<TARGET_FILE:security_probe>")
if(TARGET chess_tls)
    target_sources(security_tests PRIVATE ${PROJECT_SOURCE_DIR}/tests/tls_tests.cpp)
    target_link_libraries(security_tests PRIVATE chess_tls OpenSSL::SSL OpenSSL::Crypto)
endif()
