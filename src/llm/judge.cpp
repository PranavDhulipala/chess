/**
 * @file judge.cpp
 * @brief Asks the model which candidate moves fit a Fuzzy idea, and reads its answer.
 */
#include "llm/judge.hpp"

#include <algorithm>
#include <format>

#include "app/json.hpp"
#include "core/notation.hpp"
#include "llm/board_text.hpp"

namespace chess::llm {

namespace {

const std::string& judge_schema() {
    static const std::string schema = R"({
  "type": "object",
  "properties": {
    "why": {"type": "string"},
    "moves": {"type": "array", "maxItems": 12, "items": {"type": "string"}}
  },
  "required": ["why", "moves"]
})";
    return schema;
}

}  // namespace

std::vector<Move> read_judgement(const Position& pos, std::string_view answer, const std::vector<Move>& candidates) {
    std::vector<Move> out;
    const auto doc = parse_json(answer);
    if (!doc) return out;
    for (const Json& j : (*doc)["moves"].items()) {
        const std::string text = j.string();
        auto m = parse_san(pos, text);
        if (!m) m = parse_uci(pos, text);  // small models sometimes answer "g1f3"
        // The model only names moves: it never gets to add one the strategy doesn't allow.
        const bool candidate = m && std::ranges::find(candidates, *m) != candidates.end();
        if (candidate && std::ranges::find(out, *m) == out.end()) out.push_back(*m);
    }
    return out;
}

void LlmJudge::judge_async(const Position& pos, const std::string& idea, const std::vector<Move>& candidates,
                           std::function<void(std::vector<Move>)> done) {
    std::string list;
    for (const Move& m : candidates) list += (list.empty() ? "" : " ") + to_san(pos, m);
    const std::string prompt = std::format(
        "{}\nThe player wants {} to play in this spirit: \"{}\".\n"
        "Candidate moves: {}\n"
        "Pick the candidate moves that fit that idea best (between 1 and 6 of them), written exactly as in the list. "
        "Don't judge whether they are good chess: only whether they fit the idea. "
        "Answer as JSON: {{\"why\": one short sentence, \"moves\": [...]}}.",
        board_text(pos, pos.side_to_move()), color_name(pos.side_to_move()), idea, list);
    model_.chat_async({{{"user", prompt}}, judge_schema(), 0.3}, [pos, candidates, done = std::move(done)](ChatResult answer) {
        std::vector<Move> picked = answer ? read_judgement(pos, *answer, candidates) : std::vector<Move>{};
        // No usable answer: every candidate will do, so the game goes on.
        done(picked.empty() ? candidates : picked);
    });
}

}  // namespace chess::llm
