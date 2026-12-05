// Track 11 tests: the engine sandbox. Linux only (elsewhere: one test that
// checks the sandbox reports itself unavailable).
//
// The probe program (security_probe) runs as the child: unsandboxed it can
// open a socket; in the sandbox the same call kills it (SIGSYS) or fails
// with EPERM, depending on the policy.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>

#include <gtest/gtest.h>

#include "engine/uci_engine.hpp"
#include "platform/process.hpp"
#include "security/sandbox.hpp"

#ifdef __linux__
#include <csignal>
#include <cerrno>
#endif

using namespace chess;
using namespace chess::security;
using namespace std::chrono_literals;

#ifndef __linux__

TEST(Sandbox, IsUnavailableOffLinux) {
    EXPECT_FALSE(sandbox_supported());
    EXPECT_FALSE(Sandbox::prepare({}));
    auto engine = UciEngine::start({.exe = CHESSCPP_SECURITY_PROBE, .sandbox = SandboxPolicy{}});
    ASSERT_FALSE(engine);
    EXPECT_NE(engine.error().find("Linux only"), std::string::npos);
}

#else

namespace {

struct Run {
    std::vector<std::string> lines;
    std::optional<int> exit_code;
};

// Starts the probe (sandboxed if `policy` is set), collects its output and exit code.
std::expected<Run, std::string> run_probe(const std::string& mode, const std::optional<SandboxPolicy>& policy) {
    std::optional<Sandbox> sandbox;
    SpawnOptions options;
    if (policy) {
        auto prepared = Sandbox::prepare(*policy);
        if (!prepared) return std::unexpected(prepared.error());
        sandbox.emplace(std::move(*prepared));
        options = {&Sandbox::apply_in_child, &*sandbox};
    }
    auto child = ChildProcess::spawn(CHESSCPP_SECURITY_PROBE, {mode}, options);
    if (!child) return std::unexpected(child.error());
    Run run;
    while (auto line = child->read_line()) run.lines.push_back(*line);
    run.exit_code = child->wait_for(10s);
    return run;
}

std::string joined(const Run& r) {
    std::string s;
    for (const auto& l : r.lines) s += l + "\n";
    return s;
}

}  // namespace

TEST(Sandbox, ProgramChecksTheArchitectureAndEndsWithAllow) {
    auto sandbox = Sandbox::prepare({});
    ASSERT_TRUE(sandbox) << sandbox.error();
    const auto& p = sandbox->program();
    const auto names = Sandbox::allowed_syscalls();
    ASSERT_GT(p.size(), names.size());
    EXPECT_EQ(p.front().k, 4u);           // load seccomp_data.arch (offset 4)
    EXPECT_EQ(p.back().k, 0x7fff0000u);   // SECCOMP_RET_ALLOW
    EXPECT_EQ(p[p.size() - 2].k, 0x80000000u);  // SECCOMP_RET_KILL_PROCESS for anything else

    auto has = [&](std::string_view n) { return std::find(names.begin(), names.end(), n) != names.end(); };
    EXPECT_TRUE(has("read"));
    EXPECT_TRUE(has("futex"));
    EXPECT_FALSE(has("socket"));
    EXPECT_FALSE(has("connect"));
    EXPECT_FALSE(has("ptrace"));
    EXPECT_FALSE(has("kill"));

    auto errno_policy = Sandbox::prepare({.on_violation = SeccompViolation::Errno});
    ASSERT_TRUE(errno_policy);
    EXPECT_EQ(errno_policy->program()[errno_policy->program().size() - 2].k, 0x00050000u | EPERM);  // SECCOMP_RET_ERRNO
}

TEST(Sandbox, UnsandboxedProbeCanOpenASocket) {
    auto run = run_probe("socket", std::nullopt);
    ASSERT_TRUE(run) << run.error();
    EXPECT_EQ(joined(*run), "socket ok\n");
    EXPECT_EQ(run->exit_code, 0);
}

TEST(Sandbox, AllowedProgramRunsNormally) {
    auto run = run_probe("hello", SandboxPolicy{});
    ASSERT_TRUE(run) << run.error();
    EXPECT_EQ(joined(*run), "hello\n");
    EXPECT_EQ(run->exit_code, 0);
}

TEST(Sandbox, ForbiddenSyscallKillsTheChild) {
    auto run = run_probe("socket", SandboxPolicy{});
    ASSERT_TRUE(run) << run.error();
    EXPECT_TRUE(run->lines.empty()) << joined(*run);  // died inside socket(), before printing
    EXPECT_EQ(run->exit_code, 128 + SIGSYS);
}

TEST(Sandbox, ForbiddenSyscallFailsWithEpermInErrnoMode) {
    auto run = run_probe("socket", SandboxPolicy{.on_violation = SeccompViolation::Errno});
    ASSERT_TRUE(run) << run.error();
    EXPECT_EQ(joined(*run), "socket denied errno=" + std::to_string(EPERM) + "\n");
    EXPECT_EQ(run->exit_code, 0);
}

TEST(Sandbox, NoNewPrivsSeccompAndNoCapabilities) {
    auto run = run_probe("status", SandboxPolicy{});
    ASSERT_TRUE(run) << run.error();
    const std::string out = joined(*run);
    EXPECT_NE(out.find("NoNewPrivs:\t1"), std::string::npos) << out;
    EXPECT_NE(out.find("Seccomp:\t2"), std::string::npos) << out;  // 2 = filter mode
    EXPECT_NE(out.find("CapEff:\t0000000000000000"), std::string::npos) << out;
    EXPECT_NE(out.find("CapPrm:\t0000000000000000"), std::string::npos) << out;
}

TEST(Sandbox, OptionalNetworkNamespaceHidesTheInterfaces) {
    auto run = run_probe("netdev", SandboxPolicy{.new_namespaces = true, .seccomp = false});
    if (!run) GTEST_SKIP() << "no unprivileged user namespaces here: " << run.error();
    EXPECT_EQ(joined(*run), "interfaces 1\n");  // only "lo" (and it is down)
}

TEST(Sandbox, AFailingHookFailsTheSpawn) {
    const SpawnOptions refuse{[](const void*) { return EACCES; }, nullptr};
    auto child = ChildProcess::spawn(CHESSCPP_SECURITY_PROBE, {"hello"}, refuse);
    ASSERT_FALSE(child);
    EXPECT_NE(child.error().find("ermission denied"), std::string::npos) << child.error();

    auto missing = ChildProcess::spawn("/no/such/program", {}, {[](const void*) { return 0; }, nullptr});
    ASSERT_FALSE(missing);
    EXPECT_NE(missing.error().find("No such file"), std::string::npos) << missing.error();
}

TEST(Sandbox, StockfishPlaysInTheSandbox) {
    const char* sf = std::getenv("CHESSCPP_STOCKFISH");
    if (!sf || !*sf || !std::filesystem::exists(sf)) GTEST_SKIP() << "set CHESSCPP_STOCKFISH to run this test";
    auto engine = UciEngine::start({.exe = sf, .sandbox = SandboxPolicy{}});
    ASSERT_TRUE(engine) << engine.error();
    auto best = (*engine)->search({.fen = "7k/8/6K1/8/8/8/8/1Q6 w - - 0 1", .movetime = 100ms});
    ASSERT_EQ(best.wait_for(10s), std::future_status::ready);
    EXPECT_EQ(best.get().bestmove, "b1b8");
}

#endif
