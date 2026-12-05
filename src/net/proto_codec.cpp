#include "net/proto_codec.hpp"

#include <cstdint>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "chess.pb.h"

namespace chess::net {
namespace {

namespace pb = google::protobuf;

// One C++ field <-> one protobuf field, by reflection. A schema/struct
// mismatch (a renamed field, a changed type) is a programming error: it shows
// up as a failed decode in the round-trip test, not as silent data loss.
template <typename T>
bool to_proto(const T& value, pb::Message& msg, const pb::FieldDescriptor* f) {
    const pb::Reflection* r = msg.GetReflection();
    using FD = pb::FieldDescriptor;
    if constexpr (std::is_same_v<T, std::string>) {
        if (f->cpp_type() != FD::CPPTYPE_STRING || f->is_repeated()) return false;
        r->SetString(&msg, f, value);
    } else if constexpr (std::is_same_v<T, std::vector<std::string>>) {
        if (f->cpp_type() != FD::CPPTYPE_STRING || !f->is_repeated()) return false;
        for (const auto& s : value) r->AddString(&msg, f, s);
    } else if constexpr (std::is_same_v<T, bool>) {
        if (f->cpp_type() != FD::CPPTYPE_BOOL) return false;
        r->SetBool(&msg, f, value);
    } else if constexpr (std::is_same_v<T, std::uint32_t>) {
        if (f->cpp_type() != FD::CPPTYPE_UINT32) return false;
        r->SetUInt32(&msg, f, value);
    } else if constexpr (std::is_same_v<T, std::uint64_t>) {
        if (f->cpp_type() != FD::CPPTYPE_UINT64) return false;
        r->SetUInt64(&msg, f, value);
    } else if constexpr (std::is_same_v<T, std::int64_t>) {
        if (f->cpp_type() != FD::CPPTYPE_INT64) return false;
        r->SetInt64(&msg, f, value);
    } else {
        static_assert(sizeof(T) == 0, "field type without a protobuf mapping");
    }
    return true;
}

template <typename T>
bool from_proto(T& value, const pb::Message& msg, const pb::FieldDescriptor* f) {
    const pb::Reflection* r = msg.GetReflection();
    using FD = pb::FieldDescriptor;
    if constexpr (std::is_same_v<T, std::string>) {
        if (f->cpp_type() != FD::CPPTYPE_STRING || f->is_repeated()) return false;
        value = r->GetString(msg, f);
    } else if constexpr (std::is_same_v<T, std::vector<std::string>>) {
        if (f->cpp_type() != FD::CPPTYPE_STRING || !f->is_repeated()) return false;
        value.clear();
        for (int i = 0; i < r->FieldSize(msg, f); ++i) value.push_back(r->GetRepeatedString(msg, f, i));
    } else if constexpr (std::is_same_v<T, bool>) {
        if (f->cpp_type() != FD::CPPTYPE_BOOL) return false;
        value = r->GetBool(msg, f);
    } else if constexpr (std::is_same_v<T, std::uint32_t>) {
        if (f->cpp_type() != FD::CPPTYPE_UINT32) return false;
        value = r->GetUInt32(msg, f);
    } else if constexpr (std::is_same_v<T, std::uint64_t>) {
        if (f->cpp_type() != FD::CPPTYPE_UINT64) return false;
        value = r->GetUInt64(msg, f);
    } else if constexpr (std::is_same_v<T, std::int64_t>) {
        if (f->cpp_type() != FD::CPPTYPE_INT64) return false;
        value = r->GetInt64(msg, f);
    } else {
        static_assert(sizeof(T) == 0, "field type without a protobuf mapping");
    }
    return true;
}

template <typename M>
bool fields_to_proto(const M& m, pb::Message& msg) {
    const pb::Descriptor* d = msg.GetDescriptor();
    return std::apply(
        [&](const auto&... field) {
            [[maybe_unused]] std::size_t i = 0;  // unused for messages without fields
            bool ok = true;
            ((ok = ok && [&] {
                  const pb::FieldDescriptor* f = d->FindFieldByName(std::string(M::field_names[i++]));
                  return f != nullptr && to_proto(field, msg, f);
              }()),
             ...);
            return ok;
        },
        m.fields());
}

template <typename M>
bool fields_from_proto(M& m, const pb::Message& msg) {
    const pb::Descriptor* d = msg.GetDescriptor();
    return std::apply(
        [&](auto&... field) {
            [[maybe_unused]] std::size_t i = 0;  // unused for messages without fields
            bool ok = true;
            ((ok = ok && [&] {
                  const pb::FieldDescriptor* f = d->FindFieldByName(std::string(M::field_names[i++]));
                  return f != nullptr && from_proto(field, msg, f);
              }()),
             ...);
            return ok;
        },
        m.fields());
}

// Builds the variant alternative whose type name is `name`.
template <std::size_t... I>
std::expected<Message, std::string> body_from_proto(std::string_view name, const pb::Message& msg,
                                                    std::index_sequence<I...>) {
    std::expected<Message, std::string> out = std::unexpected("unknown message type " + std::string(name));
    ((std::variant_alternative_t<I, Message>::type_name == name
          ? (void)[&] {
                std::variant_alternative_t<I, Message> m;
                if (fields_from_proto(m, msg)) out = Message(std::move(m));
                else out = std::unexpected("schema mismatch in " + std::string(name));
            }()
          : (void)0),
     ...);
    return out;
}

}  // namespace

std::string encode_protobuf(const Envelope& envelope) {
    chesscpp::net::v1::Envelope pe;
    pe.set_version(ProtocolVersion);
    pe.set_request_id(envelope.request_id);
    std::visit(
        [&](const auto& m) {
            using M = std::decay_t<decltype(m)>;
            const pb::FieldDescriptor* body = pe.GetDescriptor()->FindFieldByName(std::string(M::type_name));
            if (body == nullptr) return;  // caught by the round-trip test
            pb::Message* sub = pe.GetReflection()->MutableMessage(&pe, body);
            (void)fields_to_proto(m, *sub);
        },
        envelope.body);
    return pe.SerializeAsString();
}

std::expected<Envelope, std::string> decode_protobuf(std::string_view bytes) {
    chesscpp::net::v1::Envelope pe;
    if (!pe.ParseFromArray(bytes.data(), static_cast<int>(bytes.size()))) return std::unexpected("malformed protobuf");
    if (pe.version() != ProtocolVersion) return std::unexpected("unsupported version " + std::to_string(pe.version()));
    const pb::OneofDescriptor* oneof = pe.GetDescriptor()->FindOneofByName("body");
    const pb::FieldDescriptor* set = pe.GetReflection()->GetOneofFieldDescriptor(pe, oneof);
    if (set == nullptr) return std::unexpected("envelope without a body");
    const pb::Message& sub = pe.GetReflection()->GetMessage(pe, set);
    auto body = body_from_proto(set->name(), sub, std::make_index_sequence<std::variant_size_v<Message>>{});
    if (!body) return std::unexpected(body.error());
    return Envelope{pe.request_id(), std::move(*body)};
}

}  // namespace chess::net
