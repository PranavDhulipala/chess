#pragma once
// A read-through, write-through LRU cache in front of the analysis table.
//
//   get(): memory first; on a miss (or a cached result too shallow) ask the
//          repository and remember what it returned.
//   put(): write to the repository first, then update memory. If the write
//          fails, memory is unchanged, so the cache never holds data the
//          database does not have.
//
// Invalidation: entries are keyed by position_key(fen) and only ever replaced
// by deeper analysis, so a stale entry can only appear if someone else writes
// the database; invalidate() / clear() handle that (e.g. after an import, or
// when the engine version changes and old evaluations should be dropped).
//
// Thread-safe: hits are served from the ConcurrentLruCache; repository calls
// (a single connection, not thread-safe) are serialized by repo_mutex_.

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>

#include "storage/lru_cache.hpp"
#include "storage/repository.hpp"

namespace chess::storage {

class AnalysisCache {
public:
    AnalysisCache(GameRepository& repository, std::size_t capacity) : repo_(repository), cache_(capacity) {}

    Result<std::optional<AnalysisRecord>> get(std::string_view fen, int min_depth) {
        const auto key = position_key(fen);
        if (auto cached = cache_.get(key); cached && cached->depth >= min_depth) return cached;
        std::optional<AnalysisRecord> found;
        {
            std::scoped_lock lock(repo_mutex_);
            auto r = repo_.get_analysis(key, min_depth);
            if (!r) return r;
            found = std::move(*r);
        }
        if (found) remember(key, *found);
        return found;
    }

    Result<void> put(const AnalysisRecord& analysis) {
        {
            std::scoped_lock lock(repo_mutex_);
            if (auto r = repo_.put_analysis(analysis); !r) return r;
        }
        auto stored = analysis;
        stored.fen = position_key(analysis.fen);
        remember(stored.fen, stored);
        return {};
    }

    void invalidate(std::string_view fen) { cache_.erase(position_key(fen)); }
    void clear() { cache_.clear(); }

    CacheStats stats() const { return cache_.stats(); }
    std::size_t size() const { return cache_.size(); }

private:
    // Keep the deepest analysis we know for each position.
    void remember(const std::string& key, const AnalysisRecord& analysis) {
        std::scoped_lock lock(remember_mutex_);  // get-then-put must not interleave
        if (auto current = cache_.peek(key); current && current->depth > analysis.depth) return;
        cache_.put(key, analysis);
    }

    GameRepository& repo_;
    std::mutex repo_mutex_;
    std::mutex remember_mutex_;
    ConcurrentLruCache<std::string, AnalysisRecord> cache_;
};

}  // namespace chess::storage
