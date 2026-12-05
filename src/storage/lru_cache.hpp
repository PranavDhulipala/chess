#pragma once
// A least-recently-used (LRU) cache, and a thread-safe wrapper.
//
// Layout: a std::list holds the entries in recency order (front = most
// recently used) and an unordered_map maps each key to its list node. Both
// get() and put() are O(1): a hash lookup plus a list splice. splice() moves
// a node without copying it or invalidating iterators, which is what makes
// keeping iterators in the map safe.
//
// Note that get() *modifies* the cache (it moves the entry to the front), so
// the thread-safe version needs an exclusive lock even for reads; a
// shared_mutex would not help. Under heavy contention, shard it: N caches,
// each with its own mutex, picked by hash(key) % N.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>

namespace chess::storage {

struct CacheStats {
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;
    std::uint64_t evictions = 0;

    double hit_rate() const {
        const auto total = hits + misses;
        return total ? static_cast<double>(hits) / static_cast<double>(total) : 0.0;
    }
};

template <typename Key, typename Value, typename Hash = std::hash<Key>>
class LruCache {
public:
    explicit LruCache(std::size_t capacity) : capacity_(capacity == 0 ? 1 : capacity) {}

    // The value for `key`, which becomes the most recently used entry.
    std::optional<Value> get(const Key& key) {
        // BEGIN SOLUTION(track12): Look the key up; on a miss count it and return nullopt; on a hit count it, splice the node to the front and return a copy of the value.
        auto it = index_.find(key);
        if (it == index_.end()) {
            ++stats_.misses;
            return std::nullopt;
        }
        ++stats_.hits;
        entries_.splice(entries_.begin(), entries_, it->second);
        return it->second->second;
        // STUB (void)key;
        // STUB return std::nullopt;
        // END SOLUTION
    }

    // Inserts or replaces; evicts the least recently used entry when full.
    void put(Key key, Value value) {
        // BEGIN SOLUTION(track12): If the key exists, replace its value and move it to the front. Otherwise, if full, evict the back entry (erase it from the map too) and insert at the front.
        if (auto it = index_.find(key); it != index_.end()) {
            it->second->second = std::move(value);
            entries_.splice(entries_.begin(), entries_, it->second);
            return;
        }
        if (entries_.size() >= capacity_) {
            index_.erase(entries_.back().first);
            entries_.pop_back();
            ++stats_.evictions;
        }
        entries_.emplace_front(std::move(key), std::move(value));
        index_.emplace(entries_.front().first, entries_.begin());
        // STUB (void)key; (void)value;
        // END SOLUTION
    }

    // contains() and peek() do not count as a use (no reordering, no stats).
    bool contains(const Key& key) const { return index_.contains(key); }
    std::optional<Value> peek(const Key& key) const {
        auto it = index_.find(key);
        if (it == index_.end()) return std::nullopt;
        return it->second->second;
    }

    bool erase(const Key& key) {
        auto it = index_.find(key);
        if (it == index_.end()) return false;
        entries_.erase(it->second);
        index_.erase(it);
        return true;
    }

    void clear() {
        entries_.clear();
        index_.clear();
    }

    std::size_t size() const { return entries_.size(); }
    std::size_t capacity() const { return capacity_; }
    CacheStats stats() const { return stats_; }

private:
    using Entry = std::pair<Key, Value>;
    std::size_t capacity_;
    std::list<Entry> entries_;  // front: most recently used
    std::unordered_map<Key, typename std::list<Entry>::iterator, Hash> index_;
    CacheStats stats_;
};

// The same interface, safe to call from many threads. Values are returned by
// copy: handing out a reference into the cache would dangle as soon as
// another thread evicts the entry.
template <typename Key, typename Value, typename Hash = std::hash<Key>>
class ConcurrentLruCache {
public:
    explicit ConcurrentLruCache(std::size_t capacity) : cache_(capacity) {}

    std::optional<Value> get(const Key& key) {
        std::scoped_lock lock(mutex_);
        return cache_.get(key);
    }
    void put(Key key, Value value) {
        std::scoped_lock lock(mutex_);
        cache_.put(std::move(key), std::move(value));
    }
    bool erase(const Key& key) {
        std::scoped_lock lock(mutex_);
        return cache_.erase(key);
    }
    void clear() {
        std::scoped_lock lock(mutex_);
        cache_.clear();
    }
    bool contains(const Key& key) const {
        std::scoped_lock lock(mutex_);
        return cache_.contains(key);
    }
    std::optional<Value> peek(const Key& key) const {
        std::scoped_lock lock(mutex_);
        return cache_.peek(key);
    }
    std::size_t size() const {
        std::scoped_lock lock(mutex_);
        return cache_.size();
    }
    std::size_t capacity() const { return cache_.capacity(); }  // never changes: no lock
    CacheStats stats() const {
        std::scoped_lock lock(mutex_);
        return cache_.stats();
    }

private:
    mutable std::mutex mutex_;
    LruCache<Key, Value, Hash> cache_;
};

}  // namespace chess::storage
