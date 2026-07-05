#pragma once
// order.hpp — the atom of the book.
// Kept small and trivially copyable: every byte is touched millions of times,
// so struct size directly affects cache behavior. Fixed-width types make the
// layout explicit and portable. next/prev are the *intrusive* list links:
// the order IS the list node (one allocation, links travel with the data).

#include <cstdint>

namespace lob {

using OrderId = std::uint64_t;
using Price   = std::int32_t;  // integer ticks; no floats inside the engine
using Qty     = std::int32_t;

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };

inline Side opposite(Side s) noexcept {
    return s == Side::Buy ? Side::Sell : Side::Buy;
}

struct Order {
    OrderId id    = 0;
    Order*  next  = nullptr;   // intrusive links: toward newer orders
    Order*  prev  = nullptr;   // toward older orders
    std::uint64_t seq = 0;     // arrival sequence number (time priority)
    Price   price = 0;         // ticks
    Qty     qty   = 0;         // remaining (unfilled) quantity
    Side    side  = Side::Buy;
};

} // namespace lob
