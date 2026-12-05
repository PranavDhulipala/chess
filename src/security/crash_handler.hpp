#pragma once
// A minimal, opt-in crash reporter (no Crashpad, no network).
//
// When the program dies from a fatal signal (Linux) or an unhandled
// exception (Windows), write a report into a directory:
//
//   Linux:   <dir>/crash-<pid>.txt    signal, fault address, version and a
//            backtrace (backtrace_symbols_fd), written with async-signal-safe
//            calls only, from an alternate signal stack (so stack overflows
//            are reported too); then the default action runs (core dump).
//   Windows: <dir>/crash-<pid>.dmp    a minidump (MiniDumpWriteDump), to open
//            in Visual Studio or WinDbg with the matching .pdb files.
//
// Opt-in: nothing is installed unless the program calls this, and the
// programs call it only when $CHESSCPP_CRASH_DIR is set. Reports never leave
// the machine; see docs/security/telemetry.md for how sending them could be
// designed (opt-in, scrubbed, user-visible).

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace chess::security {

// Installs the handler. `dir` must exist and be writable. `version` goes into
// the report (e.g. chesscpp::version_full). Call once, early in main().
std::expected<void, std::string> install_crash_handler(const std::filesystem::path& dir, std::string_view version);

// install_crash_handler($CHESSCPP_CRASH_DIR) if the variable is set; returns
// false (and does nothing) if it isn't. Prints a warning to stderr on failure.
bool install_crash_handler_from_env(std::string_view version);

// The report file name for a process id: "crash-<pid>.txt" / ".dmp".
std::string crash_report_name(unsigned long pid);

}  // namespace chess::security
