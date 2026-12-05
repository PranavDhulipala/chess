// The JSON codec (format: see codec.hpp), on nlohmann-json.

#include <array>
#include <format>
#include <limits>
#include <tuple>
#include <utility>

#include <nlohmann/json.hpp>

#include "net/codec.hpp"
#include "security/bounded.hpp"

namespace chess::net {

namespace {
using nlohmann::json;

constexpr int MaxJsonDepth = 8;

template <typename T>
bool from_json_field(const json& j, T& out) {
    if constexpr (std::is_same_v<T, bool>) {
        if (!j.is_boolean()) return false;
    } else if constexpr (std::is_integral_v<T>) {
        if (!j.is_number_integer()) return false;
        if constexpr (std::is_unsigned_v<T>) {
            // nlohmann stores negatives as signed: reject them, and values too big for T.
            if (!j.is_number_unsigned()) return false;
            if (j.get<std::uint64_t>() > std::numeric_limits<T>::max()) return false;
        }
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (!j.is_string()) return false;
    } else {
        if (!j.is_array()) return false;
        for (const auto& item : j) {
            if (!item.is_string()) return false;
        }
    }
    out = j.get<T>();
    return true;
}

using AltDecoder = bool (*)(const json&, Message&, std::string&, std::uint32_t);

template <std::size_t I>
bool decode_alternative(const json& j, Message& out, std::string& error, std::uint32_t version) {
    using T = std::variant_alternative_t<I, Message>;
    auto& msg = out.emplace<I>();
    auto fields = msg.fields();
    bool ok = true;
    [&]<std::size_t... F>(std::index_sequence<F...>) {
        (
            [&] {
                if (!ok || since_version<T>(F) > version) return;  // not in this version: keep the default
                const auto it = j.find(std::string(T::field_names[F]));
                if (it == j.end()) return;  // missing: keep the default
                if (!from_json_field(*it, std::get<F>(fields))) {
                    ok = false;
                    error = std::format("field '{}' has the wrong type", T::field_names[F]);
                }
            }(),
            ...);
    }(std::make_index_sequence<std::tuple_size_v<decltype(fields)>>{});
    return ok;
}

template <std::size_t... I>
constexpr std::array<AltDecoder, sizeof...(I)> make_decoders(std::index_sequence<I...>) {
    return {&decode_alternative<I>...};
}
constexpr auto decoders = make_decoders(std::make_index_sequence<std::variant_size_v<Message>>{});

template <std::size_t... I>
constexpr std::array<std::string_view, sizeof...(I)> make_names(std::index_sequence<I...>) {
    return {std::variant_alternative_t<I, Message>::type_name...};
}
constexpr auto names = make_names(std::make_index_sequence<std::variant_size_v<Message>>{});

}  // namespace

std::string encode_json(const Envelope& envelope, std::uint32_t version) {
    json j;
    j["v"] = version;
    j["id"] = envelope.request_id;
    std::visit(
        [&](const auto& msg) {
            using T = std::decay_t<decltype(msg)>;
            j["type"] = T::type_name;
            const auto fields = msg.fields();
            [&]<std::size_t... F>(std::index_sequence<F...>) {
                ((since_version<T>(F) <= version ? void(j[std::string(T::field_names[F])] = std::get<F>(fields)) : void()), ...);
            }(std::make_index_sequence<std::tuple_size_v<decltype(fields)>>{});
        },
        envelope.body);
    return j.dump();
}

std::expected<Envelope, std::string> decode_json(std::string_view text, std::uint32_t max_version) {
    // Track 11: our messages are flat objects. Refuse deep nesting before the
    // parser builds (and later recursively destroys) a tree of it.
    if (!security::json_nesting_depth(text, MaxJsonDepth)) return std::unexpected("JSON nested too deeply");
    json j = json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (j.is_discarded()) return std::unexpected("not valid JSON");
    if (!j.is_object()) return std::unexpected("not a JSON object");
    const auto v = j.find("v");
    if (v == j.end() || !v->is_number_unsigned() || v->get<std::uint64_t>() < MinProtocolVersion ||
        v->get<std::uint64_t>() > max_version) {
        return std::unexpected("missing or unsupported protocol version");
    }
    const auto version = static_cast<std::uint32_t>(v->get<std::uint64_t>());
    const auto type = j.find("type");
    if (type == j.end() || !type->is_string()) return std::unexpected("missing message type");
    const auto name = type->get<std::string>();
    std::size_t index = 0;
    while (index < names.size() && names[index] != name) ++index;
    if (index == names.size()) return std::unexpected(std::format("unknown message type '{}'", name));

    Envelope env;
    if (const auto id = j.find("id"); id != j.end() && !from_json_field(*id, env.request_id)) {
        return std::unexpected("bad request id");
    }
    std::string error;
    if (!decoders[index](j, env.body, error, version)) return std::unexpected(error);
    return env;
}

}  // namespace chess::net
