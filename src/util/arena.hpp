#pragma once
// Custom allocation (track 2).
//
// Arena:            a monotonic ("bump pointer") std::pmr::memory_resource
//                   over a buffer you provide. Allocation is a pointer bump,
//                   deallocation does nothing, reset() frees everything at
//                   once. Ideal for "allocate a lot, then throw it all away",
//                   e.g. everything one search allocates.
// CountingResource: wraps another resource and counts what goes through it.
// ObjectPool<T, N>: N fixed-size slots with a free list; create()/destroy()
//                   construct objects in place (placement new).
//
// All three own (or borrow) memory, so they are not copyable: a copy would
// hand out the same bytes twice (rule of five: the copy operations are
// deleted, and so are the moves, because pmr containers keep pointers to
// their resource).

#include <algorithm>
#include <bitset>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <new>
#include <span>
#include <utility>

namespace chess::util {

class Arena final : public std::pmr::memory_resource {
public:
    explicit Arena(std::span<std::byte> buffer) noexcept : buffer_(buffer) {}
    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;
    Arena(Arena&&) = delete;
    Arena& operator=(Arena&&) = delete;
    ~Arena() override = default;

    // Forget every allocation. Objects in the arena are *not* destroyed, so
    // only use it for trivially destructible data, or destroy them first.
    void reset() noexcept { used_ = 0; }
    [[nodiscard]] std::size_t used() const noexcept { return used_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return buffer_.size(); }

private:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        // BEGIN SOLUTION(track2): Bump allocation: round the current address up to `alignment`, check room, advance; else throw std::bad_alloc.
        const auto base = reinterpret_cast<std::uintptr_t>(buffer_.data());
        const std::uintptr_t start = (base + used_ + alignment - 1) & ~(std::uintptr_t{alignment} - 1);
        const std::size_t offset = start - base;
        if (offset > buffer_.size() || bytes > buffer_.size() - offset) throw std::bad_alloc();
        used_ = offset + bytes;
        return buffer_.data() + offset;
        // STUB (void)alignment; return ::operator new(bytes);
        // END SOLUTION
    }
    void do_deallocate(void*, std::size_t, std::size_t) override {}  // monotonic: freed by reset()
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }

    std::span<std::byte> buffer_;
    std::size_t used_ = 0;
};

// An Arena with its buffer built in (e.g. on the stack).
template <std::size_t Bytes>
class InlineArena {
public:
    InlineArena() = default;
    InlineArena(const InlineArena&) = delete;
    InlineArena& operator=(const InlineArena&) = delete;
    Arena& resource() noexcept { return arena_; }

private:
    alignas(std::max_align_t) std::byte storage_[Bytes];
    Arena arena_{std::span<std::byte>(storage_, Bytes)};
};

class CountingResource final : public std::pmr::memory_resource {
public:
    explicit CountingResource(std::pmr::memory_resource* upstream = std::pmr::get_default_resource()) noexcept
        : upstream_(upstream) {}
    CountingResource(const CountingResource&) = delete;
    CountingResource& operator=(const CountingResource&) = delete;

    [[nodiscard]] std::size_t allocations() const noexcept { return allocations_; }
    [[nodiscard]] std::size_t bytes_in_use() const noexcept { return in_use_; }
    [[nodiscard]] std::size_t peak_bytes() const noexcept { return peak_; }

private:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override {
        void* p = upstream_->allocate(bytes, alignment);
        ++allocations_;
        in_use_ += bytes;
        peak_ = std::max(peak_, in_use_);
        return p;
    }
    void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override {
        upstream_->deallocate(p, bytes, alignment);
        in_use_ -= bytes;
    }
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }

    std::pmr::memory_resource* upstream_;
    std::size_t allocations_ = 0, in_use_ = 0, peak_ = 0;
};

template <class T, std::size_t N>
class ObjectPool {
public:
    ObjectPool() noexcept {
        for (std::size_t i = 0; i < N; ++i) next_[i] = i + 1;  // every slot starts on the free list
    }
    ObjectPool(const ObjectPool&) = delete;
    ObjectPool& operator=(const ObjectPool&) = delete;
    ObjectPool(ObjectPool&&) = delete;
    ObjectPool& operator=(ObjectPool&&) = delete;
    ~ObjectPool() {
        for (std::size_t i = 0; i < N; ++i)
            if (live_[i]) std::destroy_at(slot(i));
    }

    // Constructs a T from `args` in a free slot. Returns nullptr when the pool is full.
    template <class... Args>
    [[nodiscard]] T* create(Args&&... args) {
        // BEGIN SOLUTION(track2): Pop a slot off the free list and construct T there with placement new (perfect forwarding).
        if (free_ == N) return nullptr;
        const std::size_t i = free_;
        T* p = ::new (static_cast<void*>(storage_ + i * sizeof(T))) T(std::forward<Args>(args)...);
        free_ = next_[i];  // only after construction succeeded: strong exception guarantee
        live_.set(i);
        return p;
        // STUB ((void)args, ...); return nullptr;
        // END SOLUTION
    }

    // Destroys an object made by create() and returns its slot to the pool.
    void destroy(T* p) noexcept {
        // BEGIN SOLUTION(track2): Find the slot index, run the destructor, push the slot onto the free list.
        const auto i = static_cast<std::size_t>(reinterpret_cast<std::byte*>(p) - storage_) / sizeof(T);
        assert(i < N && live_[i]);
        std::destroy_at(p);
        live_.reset(i);
        next_[i] = free_;
        free_ = i;
        // STUB (void)p;
        // END SOLUTION
    }

    [[nodiscard]] std::size_t size() const noexcept { return live_.count(); }
    static constexpr std::size_t capacity() noexcept { return N; }

private:
    T* slot(std::size_t i) noexcept { return std::launder(reinterpret_cast<T*>(storage_ + i * sizeof(T))); }

    alignas(T) std::byte storage_[N * sizeof(T)];
    std::size_t next_[N];  // free-list links, by slot
    std::size_t free_ = 0;  // first free slot (N = none)
    std::bitset<N> live_;
};

}  // namespace chess::util
