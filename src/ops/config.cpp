#include "ops/config.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <format>
#include <fstream>
#include <sstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace chess::ops {

namespace {

std::string upper_env(std::string_view prefix, std::string_view key) {
    std::string out(prefix);
    for (const char c : key) out.push_back(c == '.' || c == '-' ? '_' : static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    return out;
}

std::string cli_name(std::string_view key) {
    std::string out = "--";
    for (const char c : key) out.push_back(c == '_' ? '-' : c);
    return out;
}

std::string join(const std::vector<std::string>& items, std::string_view sep) {
    std::string out;
    for (const auto& s : items) {
        if (!out.empty()) out += sep;
        out += s;
    }
    return out;
}

}  // namespace

EnvLookup process_env() {
    return [](const std::string& name) -> std::optional<std::string> {
        if (const char* v = std::getenv(name.c_str())) return std::string(v);
        return std::nullopt;
    };
}

std::size_t edit_distance(std::string_view a, std::string_view b) {
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t diagonal = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t up = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0u : 1u)});
            diagonal = up;
        }
    }
    return row[b.size()];
}

Config::Config(std::vector<OptionSpec> schema, std::string env_prefix)
    : schema_(std::move(schema)), prefix_(std::move(env_prefix)) {
    for (const auto& spec : schema_) {
        if (!parse_value(spec, spec.default_value)) throw std::logic_error("config: bad default for " + spec.key);
        values_[spec.key] = {spec.default_value, "default"};
    }
}

std::expected<std::string, std::string> Config::parse_value(const OptionSpec& spec, std::string_view text) {
    switch (spec.type) {
    case OptionType::Int: {
        std::int64_t v = 0;
        const auto [p, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
        if (text.empty() || ec != std::errc{} || p != text.data() + text.size() || v < spec.min || v > spec.max) {
            return std::unexpected(std::format("expected an integer from {} to {}, got \"{}\"", spec.min, spec.max, text));
        }
        return std::to_string(v);
    }
    case OptionType::Bool:
        if (text == "true" || text == "1" || text == "yes" || text == "on") return std::string("true");
        if (text == "false" || text == "0" || text == "no" || text == "off") return std::string("false");
        return std::unexpected(std::format("expected true or false, got \"{}\"", text));
    case OptionType::String:
        if (!spec.choices.empty() && std::find(spec.choices.begin(), spec.choices.end(), text) == spec.choices.end()) {
            return std::unexpected(std::format("expected one of {}, got \"{}\"", join(spec.choices, ", "), text));
        }
        return std::string(text);
    }
    return std::unexpected("unknown option type");
}

const OptionSpec* Config::find(std::string_view key) const {
    for (const auto& s : schema_) {
        if (s.key == key) return &s;
    }
    return nullptr;
}

const OptionSpec* Config::find_cli(std::string_view name) const {
    for (const auto& s : schema_) {
        if (cli_name(s.key) == name || std::find(s.aliases.begin(), s.aliases.end(), name) != s.aliases.end()) return &s;
    }
    return nullptr;
}

std::string Config::suggest(std::string_view wrong) const {
    std::string best;
    std::size_t best_distance = 3;  // more than 2 edits away: no suggestion
    for (const auto& s : schema_) {
        const auto d = edit_distance(wrong, s.key);
        if (d < best_distance) {
            best_distance = d;
            best = s.key;
        }
    }
    return best.empty() ? "" : std::format(" (did you mean \"{}\"?)", best);
}

void Config::set(const OptionSpec& spec, std::string_view text, const std::string& source, std::vector<std::string>& errors) {
    auto v = parse_value(spec, text);
    if (!v) {
        errors.push_back(std::format("config: {}: {} (from {})", spec.key, v.error(), source));
        return;
    }
    values_[spec.key] = {std::move(*v), source};
}

void Config::add_flags(std::string_view list, std::map<std::string, std::string>& flags, const std::string& source,
                       std::vector<std::string>& errors) {
    while (!list.empty()) {
        const auto comma = list.find(',');
        std::string_view item = list.substr(0, comma);
        list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
        if (item.empty()) continue;
        const auto eq = item.find('=');
        if (eq == std::string_view::npos || eq == 0) {
            errors.push_back(std::format("config: flag \"{}\" is not NAME=VALUE (from {})", item, source));
            continue;
        }
        flags[std::string(item.substr(0, eq))] = std::string(item.substr(eq + 1));
    }
}

void Config::load_file(const std::string& path, std::vector<std::string>& errors) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        errors.push_back(std::format("config: can't read the config file {}", path));
        return;
    }
    std::stringstream text;
    text << in.rdbuf();
    const auto j = nlohmann::json::parse(text.str(), nullptr, /*allow_exceptions=*/false);
    if (j.is_discarded() || !j.is_object()) {
        errors.push_back(std::format("config: {} is not a JSON object", path));
        return;
    }
    const std::string source = "file " + path;
    for (const auto& [key, value] : j.items()) {
        if (key == "flags") {
            if (!value.is_object()) {
                errors.push_back(std::format("config: \"flags\" must be an object (in {})", path));
                continue;
            }
            for (const auto& [name, v] : value.items()) flags_[name] = v.is_string() ? v.get<std::string>() : v.dump();
            continue;
        }
        const OptionSpec* spec = find(key);
        if (!spec) {
            errors.push_back(std::format("config: unknown key \"{}\" in {}{}", key, path, suggest(key)));
            continue;
        }
        // The JSON type must match: "port": "7878" is a mistake worth reporting.
        const bool type_ok = (spec->type == OptionType::Int && value.is_number_integer()) ||
                             (spec->type == OptionType::Bool && value.is_boolean()) ||
                             (spec->type == OptionType::String && value.is_string());
        if (!type_ok) {
            const char* want = spec->type == OptionType::Int ? "an integer" : spec->type == OptionType::Bool ? "true or false" : "a string";
            errors.push_back(std::format("config: {}: expected {}, got {} (from {})", key, want, value.dump(), source));
            continue;
        }
        set(*spec, value.is_string() ? value.get<std::string>() : value.dump(), source, errors);
    }
}

std::expected<void, std::string> Config::load(const std::vector<std::string>& args, const EnvLookup& env) {
    std::vector<std::string> errors;

    // BEGIN SOLUTION(track12): The layers, lowest first: (defaults are already set) the file from --config or $<prefix>CONFIG; then each option's environment variable (upper_env(prefix_, key)); then the command line (--name VALUE, --name=VALUE, a bare --name for a Bool, --flag N=V, --help). Report unknown options with suggest(). Collect every error.
    // 1. The config file: --config on the command line wins over the environment.
    std::optional<std::string> file = env(prefix_ + "CONFIG");
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--config" && i + 1 < args.size()) file = args[i + 1];
        else if (args[i].starts_with("--config=")) file = args[i].substr(9);
    }
    if (file && !file->empty()) load_file(*file, errors);

    // 2. The environment.
    for (const auto& spec : schema_) {
        const std::string name = upper_env(prefix_, spec.key);
        if (auto v = env(name)) set(spec, *v, "env " + name, errors);
    }
    if (auto list = env(prefix_ + "FLAGS")) add_flags(*list, flags_, "env " + prefix_ + "FLAGS", errors);

    // 3. The command line.
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string name = args[i];
        std::optional<std::string> value;
        if (const auto eq = name.find('='); name.starts_with("--") && eq != std::string::npos) {
            value = name.substr(eq + 1);
            name = name.substr(0, eq);
        }
        if (name == "--help" || name == "-h") {
            help_ = true;
            continue;
        }
        if (name == "--config") {
            if (!value) ++i;  // already loaded
            continue;
        }
        if (name == "--flag") {
            if (!value && i + 1 < args.size()) value = args[++i];
            if (!value) errors.push_back("config: --flag needs NAME=VALUE");
            else add_flags(*value, flags_, "--flag", errors);
            continue;
        }
        const OptionSpec* spec = name.starts_with("--") ? find_cli(name) : nullptr;
        if (!spec) {
            const std::string key = name.starts_with("--") ? name.substr(2) : name;
            std::string k = key;
            std::replace(k.begin(), k.end(), '-', '_');
            errors.push_back(std::format("config: unknown option \"{}\"{}", name, suggest(k)));
            continue;
        }
        if (!value) {
            if (spec->type == OptionType::Bool) value = "true";  // --announce
            else if (i + 1 < args.size()) value = args[++i];
            else {
                errors.push_back(std::format("config: {} needs a value", name));
                continue;
            }
        }
        set(*spec, *value, name, errors);
    }
    // STUB (void)args; (void)env;  // only the defaults: no file, no environment, no command line
    // END SOLUTION

    if (!errors.empty()) return std::unexpected(join(errors, "\n"));
    return {};
}

const std::string& Config::str(std::string_view key) const {
    const auto it = values_.find(key);
    if (it == values_.end()) throw std::logic_error("config: no option " + std::string(key));
    return it->second.text;
}

std::int64_t Config::integer(std::string_view key) const {
    const std::string& s = str(key);
    std::int64_t v = 0;
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}

bool Config::boolean(std::string_view key) const { return str(key) == "true"; }

const std::string& Config::source(std::string_view key) const {
    const auto it = values_.find(key);
    if (it == values_.end()) throw std::logic_error("config: no option " + std::string(key));
    return it->second.source;
}

std::string Config::describe() const {
    std::string out;
    for (const auto& spec : schema_) {
        const auto& v = values_.find(spec.key)->second;
        // Anything that looks like a secret is not printed.
        const bool secret = spec.key.find("password") != std::string::npos || spec.key.find("secret") != std::string::npos;
        std::string text = secret && !v.text.empty() ? "<hidden>" : v.text;
        // A database URL can carry a password: postgresql://user:pw@host/db.
        if (const auto at = text.find('@'); text.starts_with("postgres") && at != std::string::npos) {
            if (const auto colon = text.find(':', text.find("//") + 2); colon != std::string::npos && colon < at) {
                text = text.substr(0, colon + 1) + "***" + text.substr(at);
            }
        }
        out += std::format("{:<20} = {:<30} ({})\n", spec.key, text.empty() ? "\"\"" : text, v.source);
    }
    for (const auto& [name, value] : flags_) out += std::format("flag {:<15} = {}\n", name, value);
    return out;
}

std::string Config::usage() const {
    std::string out;
    for (const auto& spec : schema_) {
        std::string name = cli_name(spec.key);
        if (spec.type != OptionType::Bool) name += spec.type == OptionType::Int ? " N" : " TEXT";
        out += std::format("  {:<26} {} [{}; env {}]\n", name, spec.help,
                           spec.default_value.empty() ? "unset" : "default " + spec.default_value, upper_env(prefix_, spec.key));
    }
    out += std::format("  {:<26} {}\n", "--config FILE", "a JSON file of the options above (and \"flags\"); env " + prefix_ + "CONFIG");
    out += std::format("  {:<26} {}\n", "--flag NAME=VALUE", "set a feature flag (repeatable); env " + prefix_ + "FLAGS=a=1,b=2");
    return out;
}

}  // namespace chess::ops
