#pragma once
// pool.hpp — fixed-size object pool allocator.
// All Order storage is pre-allocated once at construction; allocate()/
// deallocate() are O(1) pointer swaps with no heap traffic, so the hot path
// never calls new/delete. Free slots are chained through Order::next.

#include <cstddef>
#include <vector>

#include "order.hpp"

namespace lob {

class OrderPool {
public:
    explicit OrderPool(std::size_t capacity) : storage_(capacity) {
        // Build the free list front-to-back so early allocations are
        // contiguous in memory (cache-friendly).
        for (std::size_t i = capacity; i-- > 0;) {
            storage_[i].next = free_head_;
            free_head_ = &storage_[i];
        }
        free_count_ = capacity;
    }

    // Non-copyable: orders hold raw pointers into storage_.
    OrderPool(const OrderPool&) = delete;
    OrderPool& operator=(const OrderPool&) = delete;

    // Returns nullptr when exhausted (caller decides policy).
    Order* allocate() noexcept {
        if (free_head_ == nullptr) return nullptr;
        Order* o = free_head_;
        free_head_ = o->next;
        --free_count_;
        o->next = nullptr;
        o->prev = nullptr;
        return o;
    }

    void deallocate(Order* o) noexcept {
        o->id = 0;
        o->prev = nullptr;
        o->next = free_head_;
        free_head_ = o;
        ++free_count_;
    }

    std::size_t capacity()   const noexcept { return storage_.size(); }
    std::size_t free_count() const noexcept { return free_count_; }
    std::size_t in_use()     const noexcept { return storage_.size() - free_count_; }

private:
    std::vector<Order> storage_;
    Order* free_head_ = nullptr;
    std::size_t free_count_ = 0;
};

} // namespace lob
