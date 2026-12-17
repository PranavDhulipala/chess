/**
 * @file strategy_json.cpp
 * @brief The answer schema, and parsing an answer into a Strategy.
 */
#include "llm/strategy_json.hpp"

#include <format>
#include <optional>

#include "app/json.hpp"

namespace chess::llm {

// Every list has a maxItems: the model writes its answer under this schema, so a
// model that starts repeating itself ("queen, rook, queen, rook, ...") is stopped.
const std::string& strategy_schema() {
    static const std::string schema = R"({
  "type": "object",
  "properties": {
    "understood": {"type": "string"},
    "impossible": {"type": "string"},
    "summary": {"type": "string"},
    "always": {"type": "array", "maxItems": 4, "items": {"$ref": "#/$defs/rule"}},
    "steps": {
      "type": "array",
      "maxItems": 6,
      "items": {
        "type": "object",
        "properties": {
          "label": {"type": "string"},
          "moves": {"type": "integer"},
          "rules": {"type": "array", "maxItems": 8, "items": {"$ref": "#/$defs/rule"}}
        },
        "required": ["label", "moves", "rules"]
      }
    }
  },
  "required": ["understood", "impossible", "summary", "always", "steps"],
  "$defs": {
    "rule": {
      "type": "object",
      "properties": {
        "kind": {"type": "string", "enum": ["reach", "capture", "approach", "castle", "fuzzy", "keep", "only"]},
        "piece": {"type": "string"},
        "square": {"type": "string"},
        "types": {"type": "array", "maxItems": 6, "items": {"type": "string", "enum": ["pawn", "knight", "bishop", "rook", "queen", "king"]}},
        "radius": {"type": "integer"},
        "count": {"type": "integer"},
        "castle": {"type": "string", "enum": ["either", "king", "queen"]},
        "idea": {"type": "string"}
      },
      "required": ["kind"]
    }
  }
})";
    return schema;
}

namespace {

std::optional<RuleKind> kind_named(std::string_view name) {
    if (name == "reach") return RuleKind::Reach;
    if (name == "capture") return RuleKind::Capture;
    if (name == "approach") return RuleKind::Approach;
    if (name == "castle") return RuleKind::Castle;
    if (name == "fuzzy") return RuleKind::Fuzzy;
    if (name == "keep") return RuleKind::Keep;
    if (name == "only") return RuleKind::Only;
    return std::nullopt;
}

// A square field: missing or "" is NoSquare, anything else must be a1..h8.
std::expected<Square, std::string> square_field(const Json& rule, std::string_view key) {
    const std::string text = rule[key].string();
    if (text.empty()) return NoSquare;
    if (const auto s = parse_square(text)) return *s;
    return std::unexpected(std::format("'{}' is not a square (use a1..h8)", text));
}

// The "types" list as a set (0 if it's missing or empty).
std::expected<PieceTypes, std::string> types_field(const Json& rule) {
    PieceTypes types = 0;
    for (const Json& t : rule["types"].items()) {
        const auto type = parse_piece_name(t.string());
        if (!type) return std::unexpected(std::format("unknown piece type '{}'", t.string()));
        types |= type_bit(*type);
    }
    return types;
}

// One rule object. Missing fields get the defaults the instructions promise
// the model (radius 1, count 2, either wing).
std::expected<Rule, std::string> parse_rule(const Json& j) {
    Rule r;
    const auto kind = kind_named(j["kind"].string());
    if (!kind) return std::unexpected(std::format("unknown kind '{}'", j["kind"].string()));
    r.kind = *kind;

    const auto piece = square_field(j, "piece");
    if (!piece) return std::unexpected(piece.error());
    const auto target = square_field(j, "square");
    if (!target) return std::unexpected(target.error());
    r.piece = *piece;
    r.square = *target;

    const auto types = types_field(j);
    if (!types) return std::unexpected(types.error());
    r.types = *types;
    // No types given: the natural default for the kind. (Only must say who
    // may move: validate() reports an empty Only.)
    if (r.types == 0 && r.kind != RuleKind::Only) r.types = r.kind == RuleKind::Approach ? PiecesNotPawns : AllPieceTypes;

    r.radius = j["radius"].integer(1);
    r.count = j["count"].integer(2);
    const std::string castle = j["castle"].string("either");
    r.castle = castle == "king" ? 1 : castle == "queen" ? 2 : 0;
    r.idea = j["idea"].string();
    return r;
}

std::expected<std::vector<Rule>, std::string> parse_rules(const Json& list, const std::string& where) {
    std::vector<Rule> out;
    for (std::size_t i = 0; i < list.items().size(); ++i) {
        auto r = parse_rule(list.items()[i]);
        if (!r) return std::unexpected(std::format("{} rule {}: {}", where, i + 1, r.error()));
        out.push_back(std::move(*r));
    }
    return out;
}

}  // namespace

std::expected<ParsedStrategy, std::string> parse_strategy(std::string_view json, Color side) {
    auto doc = parse_json(json);
    if (!doc) return std::unexpected("the answer is not JSON: " + doc.error());
    if (!doc->is_object()) return std::unexpected("the answer must be a JSON object");
    ParsedStrategy out;
    out.understood = (*doc)["understood"].string();
    out.impossible = (*doc)["impossible"].string();
    out.strategy.side = side;
    out.strategy.summary = (*doc)["summary"].string();
    auto always = parse_rules((*doc)["always"], "always");
    if (!always) return std::unexpected(always.error());
    out.strategy.always = std::move(*always);
    const auto& steps = (*doc)["steps"].items();
    for (std::size_t i = 0; i < steps.size(); ++i) {
        Step st;
        st.label = steps[i]["label"].string();
        st.moves = steps[i]["moves"].integer(0);
        auto rules = parse_rules(steps[i]["rules"], std::format("step {}", i + 1));
        if (!rules) return std::unexpected(rules.error());
        st.rules = std::move(*rules);
        out.strategy.steps.push_back(std::move(st));
    }
    return out;
}

}  // namespace chess::llm
