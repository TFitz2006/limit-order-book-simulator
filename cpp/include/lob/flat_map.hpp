#pragma once
// flat_map.hpp — open-addressing hash map: order id -> Order*.
// One contiguous slot array, linear probing, tombstone deletion.
// Chosen over std::unordered_map (chaining) for cache locality: a lookup
// touches one cache line in the common case instead of chasing bucket
// pointers. Power-of-two capacity so the modulo is a mask.
//
// Key restrictions: id 0 is reserved as "empty", ~0 as "tombstone".
// The engine rejects id == 0 at the API boundary.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "order.hpp"

namespace lob {

class OrderMap {
public:
    explicit OrderMap(std::size_t expected = 1024) {
        std::size_t cap = 16;
        while (cap < expected * 2) cap <<= 1;
        slots_.assign(cap, Slot{});
        mask_ = cap - 1;
    }

    // Returns false if the key is already present.
    bool insert(OrderId key, Order* value) {
        if (need_rehash()) rehash(slots_.size() * 2);
        std::size_t i = hash(key) & mask_;
        std::size_t first_tomb = kNpos;
        for (;;) {
            Slot& s = slots_[i];
            if (s.key == key) return false;               // duplicate
            if (s.key == kTombstone) {
                if (first_tomb == kNpos) first_tomb = i;
            } else if (s.key == kEmpty) {
                std::size_t target = (first_tomb != kNpos) ? first_tomb : i;
                if (slots_[target].key == kTombstone) --tombs_;
                slots_[target] = Slot{key, value};
                ++size_;
                return true;
            }
            i = (i + 1) & mask_;
        }
    }

    Order* find(OrderId key) const noexcept {
        std::size_t i = hash(key) & mask_;
        for (;;) {
            const Slot& s = slots_[i];
            if (s.key == key) return s.value;
            if (s.key == kEmpty) return nullptr;
            i = (i + 1) & mask_;
        }
    }

    bool erase(OrderId key) noexcept {
        std::size_t i = hash(key) & mask_;
        for (;;) {
            Slot& s = slots_[i];
            if (s.key == key) {
                s.key = kTombstone;
                s.value = nullptr;
                --size_;
                ++tombs_;
                return true;
            }
            if (s.key == kEmpty) return false;
            i = (i + 1) & mask_;
        }
    }

    std::size_t size() const noexcept { return size_; }

private:
    struct Slot {
        OrderId key = kEmpty;
        Order* value = nullptr;
    };

    static constexpr OrderId kEmpty = 0;
    static constexpr OrderId kTombstone = ~OrderId(0);
    static constexpr std::size_t kNpos = ~std::size_t(0);

    // splitmix64 finalizer: cheap, well-mixed.
    static std::size_t hash(OrderId x) noexcept {
        x += 0x9E3779B97F4A7C15ULL;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        return static_cast<std::size_t>(x ^ (x >> 31));
    }

    bool need_rehash() const noexcept {
        // Keep (live + tombstones) under 70% load.
        return (size_ + tombs_ + 1) * 10 >= slots_.size() * 7;
    }

    void rehash(std::size_t new_cap) {
        std::vector<Slot> old;
        old.swap(slots_);
        slots_.assign(new_cap, Slot{});
        mask_ = new_cap - 1;
        size_ = 0;
        tombs_ = 0;
        for (const Slot& s : old)
            if (s.key != kEmpty && s.key != kTombstone) insert(s.key, s.value);
    }

    std::vector<Slot> slots_;
    std::size_t mask_ = 0;
    std::size_t size_ = 0;
    std::size_t tombs_ = 0;
};

} // namespace lob
