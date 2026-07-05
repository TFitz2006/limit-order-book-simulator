#pragma once
// level.hpp — one price level: an intrusive doubly-linked FIFO of orders.
// head = oldest (highest time priority, matched first)
// tail = newest (appended on arrival)
// push_back / pop_front / remove are all O(1); remove needs only the node
// pointer, which is what makes cancels O(1).

#include <cstdint>

#include "order.hpp"

namespace lob {

struct Level {
    Order* head = nullptr;
    Order* tail = nullptr;
    std::int64_t total_qty = 0;   // sum of resting qty at this price
    std::uint32_t count = 0;      // number of resting orders

    bool empty() const noexcept { return head == nullptr; }

    void push_back(Order* o) noexcept {
        o->prev = tail;
        o->next = nullptr;
        if (tail != nullptr) tail->next = o;
        else head = o;
        tail = o;
        total_qty += o->qty;
        ++count;
    }

    // Unlink an order anywhere in the list. Subtracts its *remaining* qty.
    void remove(Order* o) noexcept {
        if (o->prev != nullptr) o->prev->next = o->next;
        else head = o->next;
        if (o->next != nullptr) o->next->prev = o->prev;
        else tail = o->prev;
        total_qty -= o->qty;
        --count;
        o->next = nullptr;
        o->prev = nullptr;
    }

    // Called by the engine when the head order is partially filled.
    void reduce(Order* o, Qty amount) noexcept {
        o->qty -= amount;
        total_qty -= amount;
    }
};

} // namespace lob
