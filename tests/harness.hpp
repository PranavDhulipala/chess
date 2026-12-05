#pragma once
// A deliberately tiny test harness (no framework, nothing to download).
// Track 3 replaces it with GoogleTest; until then every test file uses this.
//
//   TEST_CASE(name) { CHECK(x); CHECK_EQ(a, b); }
//   int main() { return run_all_tests(); }

#include <chrono>
#include <format>
#include <functional>
#include <iostream>
#include <string_view>
#include <vector>

namespace harness {

inline int g_failures = 0;

struct TestCase {
    std::string_view name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar {
    Registrar(std::string_view name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

inline int run_all_tests() {
    for (const auto& t : registry()) {
        const int before = g_failures;
        const auto t0 = std::chrono::steady_clock::now();
        try {
            t.fn();
        } catch (const std::exception& e) {
            ++g_failures;
            std::cerr << std::format("  unexpected exception: {}\n", e.what());
        }
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);
        std::cout << std::format("[{}] {} ({} ms)\n", g_failures == before ? "PASS" : "FAIL", t.name, ms.count());
    }
    std::cout << (g_failures ? std::format("{} check(s) failed\n", g_failures) : "All tests passed\n");
    return g_failures ? 1 : 0;
}

}  // namespace harness

#define HARNESS_CONCAT2(a, b) a##b
#define HARNESS_CONCAT(a, b) HARNESS_CONCAT2(a, b)

#define TEST_CASE(name)                                                                            \
    static void HARNESS_CONCAT(test_fn_, __LINE__)();                                              \
    static const harness::Registrar HARNESS_CONCAT(test_reg_, __LINE__){name, HARNESS_CONCAT(test_fn_, __LINE__)}; \
    static void HARNESS_CONCAT(test_fn_, __LINE__)()

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            ++harness::g_failures;                                                                 \
            std::cerr << std::format("  {}({}): CHECK failed: {}\n", __FILE__, __LINE__, #expr);   \
        }                                                                                          \
    } while (false)

#define CHECK_EQ(a, b)                                                                             \
    do {                                                                                           \
        const auto& va_ = (a);                                                                     \
        const auto& vb_ = (b);                                                                     \
        if (!(va_ == vb_)) {                                                                       \
            ++harness::g_failures;                                                                 \
            std::cerr << std::format("  {}({}): CHECK_EQ failed: {} == {}\n    left:  {}\n    right: {}\n", \
                                     __FILE__, __LINE__, #a, #b, va_, vb_);                        \
        }                                                                                          \
    } while (false)
