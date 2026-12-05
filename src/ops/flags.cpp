#include "ops/flags.hpp"

#include <charconv>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <sstream>

#include <nlohmann/json.hpp>

namespace chess::ops {

FeatureFlags::FeatureFlags(Map initial) : base_(std::move(initial)) {
    std::unique_lock lock(mutex_);
    publish(base_);
}

void FeatureFlags::publish(Map next) {
    current_ = std::make_shared<const Map>(std::move(next));
    ++generation_;
}

bool FeatureFlags::enabled(std::string_view name, bool fallback) const {
    const std::string v = text(name);
    if (v == "true" || v == "1" || v == "on" || v == "yes") return true;
    if (v == "false" || v == "0" || v == "off" || v == "no") return false;
    return fallback;
}

std::int64_t FeatureFlags::number(std::string_view name, std::int64_t fallback) const {
    const std::string v = text(name);
    std::int64_t out = 0;
    const auto [p, ec] = std::from_chars(v.data(), v.data() + v.size(), out);
    if (v.empty() || ec != std::errc{} || p != v.data() + v.size()) return fallback;
    return out;
}

std::string FeatureFlags::text(std::string_view name, std::string_view fallback) const {
    std::shared_ptr<const Map> snap;
    {
        std::shared_lock lock(mutex_);
        snap = current_;
    }
    const auto it = snap->find(name);
    return it == snap->end() ? std::string(fallback) : it->second;
}

void FeatureFlags::set(std::string name, std::string value) {
    std::unique_lock lock(mutex_);
    overlay_[std::move(name)] = std::move(value);
    Map next = base_;
    for (const auto& [k, v] : overlay_) next[k] = v;
    publish(std::move(next));
}

void FeatureFlags::replace(Map values) {
    std::unique_lock lock(mutex_);
    overlay_ = std::move(values);
    Map next = base_;
    for (const auto& [k, v] : overlay_) next[k] = v;
    publish(std::move(next));
}

FeatureFlags::Map FeatureFlags::snapshot() const {
    std::shared_lock lock(mutex_);
    return *current_;
}

std::uint64_t FeatureFlags::generation() const {
    std::shared_lock lock(mutex_);
    return generation_;
}

std::string FeatureFlags::to_json() const {
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [k, v] : snapshot()) j[k] = v;
    return j.dump();
}

std::expected<FeatureFlags::Map, std::string> FeatureFlags::parse_json(std::string_view text) {
    const auto j = nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (j.is_discarded() || !j.is_object()) return std::unexpected("flags: not a JSON object");
    Map out;
    for (const auto& [name, v] : j.items()) {
        if (v.is_object() || v.is_array() || v.is_null()) return std::unexpected("flags: \"" + name + "\" must be a string, number or boolean");
        out[name] = v.is_string() ? v.get<std::string>() : v.dump();
    }
    return out;
}

FlagsWatcher::FlagsWatcher(FeatureFlags& flags, std::filesystem::path file, std::chrono::milliseconds interval,
                           std::function<void(std::string_view)> on_event)
    : flags_(flags), file_(std::move(file)), on_event_(std::move(on_event)) {
    if (auto r = poll(); !r && on_event_) on_event_(r.error());
    thread_ = std::jthread([this, interval](std::stop_token stop) {
        std::mutex m;
        std::condition_variable_any cv;
        std::unique_lock lock(m);
        while (!stop.stop_requested()) {
            cv.wait_for(lock, stop, interval, [] { return false; });  // wakes at once on stop
            if (stop.stop_requested()) break;
            auto r = poll();
            if (on_event_) {
                if (!r) on_event_(r.error());
                else if (*r) on_event_("flags reloaded");
            }
        }
    });
}

FlagsWatcher::~FlagsWatcher() {
    thread_.request_stop();
    if (thread_.joinable()) thread_.join();
}

std::expected<bool, std::string> FlagsWatcher::poll() {
    // BEGIN SOLUTION(track12): Reload on change: read the file (a missing or unreadable file is an error value, not an exception); if its content differs from the last content seen, parse_json it and replace() the flags. A file that doesn't parse keeps the old flags (and is retried only after it changes again).
    std::ifstream in(file_, std::ios::binary);
    if (!in) return std::unexpected("flags file " + file_.string() + ": can't read it");
    std::stringstream buffer;
    buffer << in.rdbuf();
    std::string text = buffer.str();
    // Comparing the (small) content, not the modification time: two writes
    // within the file system's timestamp resolution still count as a change.
    if (loaded_once_ && text == last_content_) return false;
    loaded_once_ = true;
    last_content_ = std::move(text);
    auto parsed = FeatureFlags::parse_json(last_content_);
    if (!parsed) return std::unexpected(parsed.error() + " (keeping the previous flags)");
    flags_.replace(std::move(*parsed));
    return true;
    // STUB return false;  // never reloads: flags are fixed at startup
    // END SOLUTION
}

}  // namespace chess::ops
