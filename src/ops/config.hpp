#pragma once
// Configuration in layers, each overriding the one before:
//
//   built-in defaults  <  config file (JSON)  <  environment  <  command line
//
// - the file is for what an operator writes down once (--config FILE or
//   $CHESSCPP_CONFIG);
// - the environment is how containers and systemd pass settings
//   (CHESSCPP_PORT=7878: the prefix + the key in capitals);
// - the command line wins, for a one-off override while debugging.
//
// Every value is validated against a schema (type, range, allowed values)
// and every error is reported at once, with where the bad value came from:
//
//   config: port: expected an integer from 0 to 65535, got "80x" (from env CHESSCPP_PORT)
//   config: unknown key "idle_timout_s" in /etc/chess.json (did you mean "idle_timeout_s"?)
//
// A program that starts with a wrong setting is worse than one that refuses
// to start: fail fast, at startup, with a message an operator can act on.
// `describe()` prints the effective configuration and the source of each value.
//
// Feature flags ride along: the file's "flags" object, $CHESSCPP_FLAGS
// ("a=1,b=true") and --flag NAME=VALUE (repeatable). See flags.hpp.

#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace chess::ops {

enum class OptionType { String, Int, Bool };

struct OptionSpec {
    // A constructor, not an aggregate: a table row can stop after any
    // field without -Wmissing-field-initializers.
    OptionSpec(std::string key_, OptionType type_ = OptionType::String, std::string default_value_ = {}, std::string help_ = {},
               std::int64_t min_ = 0, std::int64_t max_ = std::numeric_limits<std::int64_t>::max(),
               std::vector<std::string> choices_ = {}, std::vector<std::string> aliases_ = {})
        : key(std::move(key_)), type(type_), default_value(std::move(default_value_)), help(std::move(help_)), min(min_), max(max_),
          choices(std::move(choices_)), aliases(std::move(aliases_)) {}

    std::string key;  // snake_case: "drain_timeout_s" -> --drain-timeout-s, CHESSCPP_DRAIN_TIMEOUT_S
    OptionType type = OptionType::String;
    std::string default_value;
    std::string help;
    std::int64_t min = 0;                                     // Int only
    std::int64_t max = std::numeric_limits<std::int64_t>::max();  // Int only
    std::vector<std::string> choices;                         // String only; empty: anything
    std::vector<std::string> aliases;                         // more command-line spellings: "--idle-timeout"
};

// Looks up an environment variable (injectable for tests).
using EnvLookup = std::function<std::optional<std::string>(const std::string& name)>;
EnvLookup process_env();

class Config {
public:
    explicit Config(std::vector<OptionSpec> schema, std::string env_prefix = "CHESSCPP_");

    // Loads every layer. On error: every problem found, one per line.
    // `args` excludes the program name. `--config FILE` / $<prefix>CONFIG
    // name the file; `--help` sets help_requested().
    std::expected<void, std::string> load(const std::vector<std::string>& args, const EnvLookup& env);

    const std::string& str(std::string_view key) const;
    std::int64_t integer(std::string_view key) const;
    bool boolean(std::string_view key) const;
    // Where the value came from: "default", "file /x.json", "env CHESSCPP_PORT", "--port".
    const std::string& source(std::string_view key) const;

    const std::map<std::string, std::string>& flags() const { return flags_; }
    bool help_requested() const { return help_; }

    std::string describe() const;  // "port = 7878   (env CHESSCPP_PORT)" per line
    std::string usage() const;     // every option with its help and default

    // Checks one textual value against its spec; the normalized value or an
    // error message (without the "config:" prefix and the source).
    static std::expected<std::string, std::string> parse_value(const OptionSpec& spec, std::string_view text);

private:
    struct Value {
        std::string text;
        std::string source;
    };
    const OptionSpec* find(std::string_view key) const;
    const OptionSpec* find_cli(std::string_view name) const;
    std::string suggest(std::string_view wrong) const;
    void set(const OptionSpec& spec, std::string_view text, const std::string& source, std::vector<std::string>& errors);
    void load_file(const std::string& path, std::vector<std::string>& errors);
    static void add_flags(std::string_view list, std::map<std::string, std::string>& flags, const std::string& source,
                          std::vector<std::string>& errors);

    std::vector<OptionSpec> schema_;
    std::string prefix_;
    std::map<std::string, Value, std::less<>> values_;
    std::map<std::string, std::string> flags_;
    bool help_ = false;
};

// Edit distance (insert, delete, substitute = 1), for "did you mean".
std::size_t edit_distance(std::string_view a, std::string_view b);

}  // namespace chess::ops
