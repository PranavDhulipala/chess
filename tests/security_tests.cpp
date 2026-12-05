// Track 11 tests: bounded parsing, secrets, the crash handler, and the input
// limits applied to engine output. Sandbox tests: sandbox_tests.cpp; TLS:
// tls_tests.cpp; the daemon protocol limits: daemon_limits_tests.cpp (Linux).

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <string>

#include <gtest/gtest.h>

#include "engine/uci.hpp"
#include "platform/process.hpp"
#include "security/bounded.hpp"
#include "security/crash_handler.hpp"
#include "security/secrets.hpp"

#ifndef _WIN32
#include <sys/resource.h>
#include <sys/stat.h>
#endif

using namespace chess;
using namespace chess::security;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

void set_env(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

// A fresh, empty temporary directory, removed at the end of the test.
struct TempDir {
    fs::path path;
    TempDir() {
        std::random_device rd;
        path = fs::temp_directory_path() / ("chesscpp-t11-" + std::to_string(rd()) + std::to_string(rd()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void write_file(const fs::path& p, std::string_view text) {
    std::ofstream out(p, std::ios::binary);
    out << text;
}

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::span<const std::byte> as_bytes(std::string_view s) {
    return {reinterpret_cast<const std::byte*>(s.data()), s.size()};
}

}  // namespace

// ---------------------------------------------------------------------------
// Checked arithmetic

TEST(Checked, AddDetectsOverflowBothWays) {
    constexpr int max = std::numeric_limits<int>::max();
    constexpr int min = std::numeric_limits<int>::min();
    EXPECT_EQ(checked_add(2, 3), 5);
    EXPECT_EQ(checked_add(max, 0), max);
    EXPECT_FALSE(checked_add(max, 1));
    EXPECT_FALSE(checked_add(min, -1));
    EXPECT_EQ(checked_add(min, max), -1);
    EXPECT_EQ(checked_add<std::uint8_t>(200, 55), std::uint8_t{255});
    EXPECT_FALSE(checked_add<std::uint8_t>(200, 56));
    EXPECT_FALSE(checked_add<std::size_t>(std::numeric_limits<std::size_t>::max(), 1));
}

TEST(Checked, MulDetectsOverflowIncludingSignCases) {
    EXPECT_EQ(checked_mul(6, 7), 42);
    EXPECT_EQ(checked_mul(0, std::numeric_limits<int>::min()), 0);
    EXPECT_FALSE(checked_mul(std::numeric_limits<int>::min(), -1));  // the classic one
    EXPECT_FALSE(checked_mul(std::numeric_limits<int>::max(), 2));
    EXPECT_FALSE(checked_mul(std::numeric_limits<int>::min(), 2));
    EXPECT_EQ(checked_mul(-46341, 46340), -46341 * 46340);
    EXPECT_FALSE(checked_mul(46341, 46341));
    EXPECT_FALSE(checked_mul(-46341, -46341));
    EXPECT_EQ(checked_mul<std::int8_t>(-8, 16), std::int8_t{-128});
    EXPECT_FALSE(checked_mul<std::int8_t>(-8, -16));
    // count * element size: the allocation-size bug
    EXPECT_FALSE(checked_mul<std::uint32_t>(0x40000001u, 4u));
    EXPECT_EQ(checked_mul<std::uint32_t>(0x3fffffffu, 4u), 0xfffffffcu);
}

TEST(Checked, MulMatchesWideArithmeticExhaustivelyForInt8) {
    for (int a = -128; a <= 127; ++a) {
        for (int b = -128; b <= 127; ++b) {
            const int wide = a * b;
            const bool fits = wide >= -128 && wide <= 127;
            const auto r = checked_mul<std::int8_t>(static_cast<std::int8_t>(a), static_cast<std::int8_t>(b));
            ASSERT_EQ(r.has_value(), fits) << a << " * " << b;
            if (fits) {
                ASSERT_EQ(*r, wide);
            }
            const int sum = a + b;
            ASSERT_EQ(checked_add<std::int8_t>(static_cast<std::int8_t>(a), static_cast<std::int8_t>(b)).has_value(),
                      sum >= -128 && sum <= 127);
        }
    }
}

TEST(Checked, ParseUintIsStrict) {
    EXPECT_EQ(parse_uint<unsigned>("123"), 123u);
    EXPECT_EQ(parse_uint<unsigned>("0"), 0u);
    EXPECT_FALSE(parse_uint<unsigned>(""));
    EXPECT_FALSE(parse_uint<unsigned>("-1"));
    EXPECT_FALSE(parse_uint<unsigned>("+1"));
    EXPECT_FALSE(parse_uint<unsigned>(" 1"));
    EXPECT_FALSE(parse_uint<unsigned>("12a"));
    EXPECT_FALSE(parse_uint<unsigned>("0x10"));
    EXPECT_FALSE(parse_uint<std::uint16_t>("65536"));
    EXPECT_FALSE(parse_uint<unsigned>("1001", 1000u));
    EXPECT_EQ(parse_uint<unsigned>("1000", 1000u), 1000u);
}

TEST(Checked, PrintableAscii) {
    EXPECT_TRUE(is_printable_ascii("go movetime 100"));
    EXPECT_FALSE(is_printable_ascii(std::string_view("a\0b", 3)));
    EXPECT_FALSE(is_printable_ascii("\x1b[2J"));
    EXPECT_FALSE(is_printable_ascii("caf\xc3\xa9"));
    EXPECT_FALSE(is_printable_ascii("a\tb"));
    EXPECT_TRUE(is_printable_ascii("a\tb", /*allow_tab=*/true));
}

// ---------------------------------------------------------------------------
// ByteReader

TEST(ByteReader, ReadsBigEndianFields) {
    const std::string data("\x01\x02\x03\x04\x05\x06\x07", 7);
    ByteReader r(data);
    EXPECT_EQ(r.u8(), 0x01);
    EXPECT_EQ(r.u16be(), 0x0203);
    EXPECT_EQ(r.u32be(), 0x04050607u);
    EXPECT_TRUE(r.empty());
    EXPECT_EQ(r.u8().error(), ReadError::Truncated);
}

TEST(ByteReader, FailedReadsConsumeNothing) {
    const std::string data("\x01\x02\x03", 3);
    ByteReader r(data);
    EXPECT_FALSE(r.u32be());
    EXPECT_EQ(r.position(), 0u);
    EXPECT_FALSE(r.bytes(4));
    EXPECT_EQ(r.position(), 0u);
    EXPECT_FALSE(r.bytes(std::numeric_limits<std::size_t>::max()));  // no wrap-around
    EXPECT_EQ(r.bytes(3)->size(), 3u);
}

TEST(ByteReader, LengthPrefixedHonoursBothLimits) {
    // 2-byte length 5, then "hello", then a 1-byte length that lies (9 > what's left).
    const std::string data = std::string("\x00\x05hello", 7) + std::string("\x09xy", 3);
    ByteReader r(data);
    const auto hello = r.length_prefixed(2, 64);
    ASSERT_TRUE(hello);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(hello->data()), hello->size()), "hello");

    const std::size_t before = r.position();
    const auto lie = r.length_prefixed(1, 64);
    ASSERT_FALSE(lie);
    EXPECT_EQ(lie.error(), ReadError::Truncated);
    EXPECT_EQ(r.position(), before);  // nothing consumed

    // A length over the caller's limit is TooLong, even if the bytes are there.
    ByteReader big(std::string_view("\x00\x00\x00\x04" "abcd", 8));
    EXPECT_EQ(big.length_prefixed(4, 3).error(), ReadError::TooLong);
    EXPECT_EQ(big.position(), 0u);
    EXPECT_EQ(big.length_prefixed(4, 4)->size(), 4u);
}

TEST(ByteReader, LengthPrefixedSurvivesAHugeLength) {
    ByteReader r(as_bytes(std::string_view("\xff\xff\xff\xff" "x", 5)));
    EXPECT_EQ(r.length_prefixed(4, std::numeric_limits<std::size_t>::max()).error(), ReadError::Truncated);
}

// ---------------------------------------------------------------------------
// Nesting limits

TEST(Depth, GuardsCountAndRelease) {
    DepthLimit limit(2);
    {
        DepthGuard a(limit);
        EXPECT_TRUE(a);
        DepthGuard b(limit);
        EXPECT_TRUE(b);
        DepthGuard c(limit);
        EXPECT_FALSE(c);
        EXPECT_EQ(limit.depth(), 2);
    }
    EXPECT_EQ(limit.depth(), 0);
}

TEST(Depth, RecursiveParserStopsInsteadOfOverflowingTheStack) {
    // A toy recursive parser for nested parentheses, like a JSON array parser.
    struct Parser {
        std::string_view s;
        std::size_t i = 0;
        DepthLimit depth{100};
        bool value() {
            DepthGuard guard(depth);
            if (!guard) return false;
            if (i < s.size() && s[i] == '(') {
                ++i;
                while (i < s.size() && s[i] == '(')
                    if (!value()) return false;
                if (i >= s.size() || s[i] != ')') return false;
                ++i;
            }
            return true;
        }
    };
    const std::string deep(1'000'000, '(');  // would need a million stack frames
    Parser p{deep};
    EXPECT_FALSE(p.value());

    Parser ok{"((()()))"};
    EXPECT_TRUE(ok.value());
}

TEST(Depth, NestingDepthPrecheck) {
    EXPECT_EQ(nesting_depth("1. e4 (1. d4 (1. c4)) e5", '(', ')', 8), 2);
    EXPECT_FALSE(nesting_depth(std::string(100, '('), '(', ')', 8));
    EXPECT_FALSE(nesting_depth("())", '(', ')', 8));
    EXPECT_EQ(nesting_depth("no parens", '(', ')', 8), 0);
}

TEST(Depth, JsonNestingIgnoresBracketsInStrings) {
    EXPECT_EQ(json_nesting_depth(R"({"a":[1,{"b":2}]})", 8), 3);
    // (Not a raw string inside the macro: MSVC 19.34 mis-lexes R"(...\"...)" in macro arguments.)
    const std::string chat = "{\"chat\":\"]]] {{{ \\\"[\\\" \"}";
    EXPECT_EQ(json_nesting_depth(chat, 8), 1);
    EXPECT_FALSE(json_nesting_depth(std::string(10000, '['), 32));
    EXPECT_FALSE(json_nesting_depth(R"({"a":1}})", 8));
}

// ---------------------------------------------------------------------------
// Secrets

TEST(Secrets, SecureZeroZeroes) {
    std::array<char, 32> buf{};
    buf.fill('s');
    secure_zero(buf.data(), buf.size());
    for (const char c : buf) EXPECT_EQ(c, '\0');
}

TEST(Secrets, SecretWipesAndNeverPrints) {
    Secret s(std::string("hunter2-hunter2-hunter2-hunter2!"));  // longer than the small-string buffer
    EXPECT_EQ(s.reveal(), "hunter2-hunter2-hunter2-hunter2!");
    EXPECT_EQ(s.redacted(), "<secret, 32 bytes>");
    EXPECT_EQ(s.redacted().find("hunter"), std::string::npos);
    EXPECT_TRUE(s.equals("hunter2-hunter2-hunter2-hunter2!"));
    EXPECT_FALSE(s.equals("hunter2-hunter2-hunter2-hunter2?"));
    EXPECT_FALSE(s.equals("hunter2"));

    Secret moved = std::move(s);
    EXPECT_TRUE(s.empty());  // NOLINT(bugprone-use-after-move): checking the moved-from state on purpose
    EXPECT_EQ(moved.size(), 32u);
    moved.wipe();
    EXPECT_TRUE(moved.empty());
}

TEST(Secrets, LoadsFromTheEnvironmentFirst) {
    set_env("CHESSCPP_T11_TOKEN", "from-env");
    set_env("CHESSCPP_T11_TOKEN_FILE", nullptr);
    auto s = load_secret("CHESSCPP_T11_TOKEN");
    ASSERT_TRUE(s) << s.error();
    EXPECT_EQ(s->reveal(), "from-env");
    set_env("CHESSCPP_T11_TOKEN", nullptr);

    auto missing = load_secret("CHESSCPP_T11_TOKEN");
    ASSERT_FALSE(missing);
    EXPECT_NE(missing.error().find("CHESSCPP_T11_TOKEN_FILE"), std::string::npos);
}

TEST(Secrets, LoadsFromAPrivateFile) {
    TempDir dir;
    if (inside_git_checkout(dir.path)) GTEST_SKIP() << "the temp directory is inside a git checkout";
    const auto file = dir.path / "token";
    write_file(file, "s3cret\n");
#ifndef _WIN32
    ::chmod(file.c_str(), 0600);
#endif
    set_env("CHESSCPP_T11_TOKEN", nullptr);
    set_env("CHESSCPP_T11_TOKEN_FILE", file.string().c_str());
    auto s = load_secret("CHESSCPP_T11_TOKEN");
    set_env("CHESSCPP_T11_TOKEN_FILE", nullptr);
    ASSERT_TRUE(s) << s.error();
    EXPECT_EQ(s->reveal(), "s3cret");  // trailing newline removed
}

TEST(Secrets, RefusesFilesInsideAGitCheckout) {
    TempDir dir;
    fs::create_directories(dir.path / "repo" / ".git");
    fs::create_directories(dir.path / "repo" / "config");
    const auto file = dir.path / "repo" / "config" / "token";
    write_file(file, "committed-by-mistake");
#ifndef _WIN32
    ::chmod(file.c_str(), 0600);
#endif
    auto s = read_secret_file(file);
    ASSERT_FALSE(s);
    EXPECT_NE(s.error().find("git checkout"), std::string::npos);
}

TEST(Secrets, RefusesOversizedFiles) {
    TempDir dir;
    if (inside_git_checkout(dir.path)) GTEST_SKIP() << "the temp directory is inside a git checkout";
    const auto file = dir.path / "big";
    write_file(file, std::string(100, 'x'));
#ifndef _WIN32
    ::chmod(file.c_str(), 0600);
#endif
    auto s = read_secret_file(file, {.max_size = 99});
    ASSERT_FALSE(s);
    EXPECT_NE(s.error().find("larger than"), std::string::npos);
    EXPECT_TRUE(read_secret_file(file, {.max_size = 100}));
}

#ifndef _WIN32
TEST(Secrets, RefusesFilesOthersCanReadAndSymlinks) {
    TempDir dir;
    const auto file = dir.path / "token";
    write_file(file, "s3cret");
    ::chmod(file.c_str(), 0644);
    auto open = read_secret_file(file);
    ASSERT_FALSE(open);
    EXPECT_NE(open.error().find("chmod 600"), std::string::npos);

    ::chmod(file.c_str(), 0600);
    EXPECT_TRUE(read_secret_file(file));

    fs::create_symlink(file, dir.path / "link");
    auto link = read_secret_file(dir.path / "link");
    ASSERT_FALSE(link);
    EXPECT_NE(link.error().find("symbolic link"), std::string::npos);
}
#endif

// ---------------------------------------------------------------------------
// Crash handler: run the probe, let it crash, look at the report.

namespace {
#ifndef _WIN32
// No core files from the crashing probe: RLIMIT_CORE 0, in the child only.
int no_core_dumps(const void*) {
    const rlimit zero{0, 0};
    return ::setrlimit(RLIMIT_CORE, &zero) == 0 ? 0 : errno;
}
#endif
}  // namespace

TEST(CrashHandler, WritesAReportWhenTheProgramCrashes) {
    TempDir dir;
    SpawnOptions options;
#ifndef _WIN32
    options.before_exec = no_core_dumps;
#endif
    auto probe = ChildProcess::spawn(CHESSCPP_SECURITY_PROBE, {"crash", dir.path.string()}, options);
    ASSERT_TRUE(probe) << probe.error();
    EXPECT_EQ(probe->read_line(), "crashing");
    while (probe->read_line()) {
    }
    const auto code = probe->wait_for(10s);
    ASSERT_TRUE(code);
    EXPECT_NE(*code, 0);

    std::vector<fs::path> reports;
    for (const auto& e : fs::directory_iterator(dir.path)) reports.push_back(e.path());
    ASSERT_EQ(reports.size(), 1u);
    EXPECT_TRUE(reports[0].filename().string().starts_with("crash-"));
    EXPECT_GT(fs::file_size(reports[0]), 0u);
#ifdef _WIN32
    EXPECT_EQ(reports[0].extension(), ".dmp");
    EXPECT_EQ(static_cast<unsigned>(*code), 0xC0000005u);  // EXCEPTION_ACCESS_VIOLATION
    EXPECT_EQ(read_file(reports[0]).substr(0, 4), "MDMP");  // minidump signature
#else
    EXPECT_EQ(*code, 128 + 11);  // killed by SIGSEGV after the handler re-raised it
    const std::string report = read_file(reports[0]);
    EXPECT_NE(report.find("version: probe-1.0"), std::string::npos) << report;
    EXPECT_NE(report.find("signal: 11 (SIGSEGV)"), std::string::npos) << report;
    EXPECT_NE(report.find("address: 0x0"), std::string::npos) << report;
    EXPECT_NE(report.find("backtrace:"), std::string::npos) << report;
#endif
}

TEST(CrashHandler, IsOptIn) {
    set_env("CHESSCPP_CRASH_DIR", nullptr);
    EXPECT_FALSE(install_crash_handler_from_env("test"));
    EXPECT_EQ(crash_report_name(42).substr(0, 9), "crash-42.");
}

// ---------------------------------------------------------------------------
// Engine output is untrusted input too

TEST(EngineInput, ChildProcessCutsOverlongLines) {
    auto probe = ChildProcess::spawn(CHESSCPP_SECURITY_PROBE, {"longline", "200000"});
    ASSERT_TRUE(probe) << probe.error();
    const auto first = probe->read_line();
    ASSERT_TRUE(first);
    EXPECT_EQ(first->size(), ChildProcess::MaxLineLength);
    EXPECT_EQ(probe->read_line(), "after");  // the rest of the long line was dropped, not served as lines
    EXPECT_EQ(probe->read_line(), std::nullopt);
}

TEST(EngineInput, ParseInfoRejectsOutOfRangeFields) {
    EXPECT_TRUE(parse_info("info depth 5 multipv 256 score cp 1 pv e2e4"));
    EXPECT_FALSE(parse_info("info depth 5 multipv 257 score cp 1 pv e2e4"));
    EXPECT_FALSE(parse_info("info depth 5 multipv 0 score cp 1 pv e2e4"));
    EXPECT_FALSE(parse_info("info depth 5 multipv -3 score cp 1 pv e2e4"));
    EXPECT_FALSE(parse_info("info depth -1 score cp 1 pv e2e4"));

    std::string long_pv = "info depth 5 score cp 1 pv";
    for (int i = 0; i < 1000; ++i) long_pv += " e2e4";
    const auto info = parse_info(long_pv);
    ASSERT_TRUE(info);
    EXPECT_EQ(info->pv.size(), MaxPvLength);
}
