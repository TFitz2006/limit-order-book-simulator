#pragma once
// book.hpp — all prices, both sides.
// Price levels live in a contiguous std::vector<Level> indexed by tick over a
// bounded range [1, max_tick] — deliberately NOT a std::map. Level access is
// O(1) array indexing in one cache-friendly block, and the best-bid/best-ask
// scan is a linear walk the prefetcher loves. The trade: the price range is
// bounded up front and empty levels cost memory. Best bid/ask are tracked by
// cursors nudged inward when a better order arrives and rescanned outward
// only when the best level empties.

#include <cstdint>
#include <vector>

#include "level.hpp"
#include "order.hpp"

namespace lob {

class Book {
public:
    explicit Book(Price max_tick)
        : max_tick_(max_tick),
          bids_(static_cast<std::size_t>(max_tick) + 2),
          asks_(static_cast<std::size_t>(max_tick) + 2),
          best_ask_(static_cast<Price>(max_tick + 1)) {}

    Price max_tick() const noexcept { return max_tick_; }

    bool has_bid() const noexcept { return best_bid_ != kNoBid; }
    bool has_ask() const noexcept { return best_ask_ != no_ask(); }
    Price best_bid() const noexcept { return best_bid_; }   // 0 if none
    Price best_ask() const noexcept { return best_ask_; }   // max_tick+1 if none

    Level& level_at(Side side, Price price) noexcept {
        return (side == Side::Buy ? bids_ : asks_)[static_cast<std::size_t>(price)];
    }
    const Level& level_at(Side side, Price price) const noexcept {
        return (side == Side::Buy ? bids_ : asks_)[static_cast<std::size_t>(price)];
    }

    // Rest an order (append at tail = lowest time priority at its price).
    void add(Order* o) noexcept {
        level_at(o->side, o->price).push_back(o);
        if (o->side == Side::Buy) {
            ++bid_orders_;
            if (best_bid_ == kNoBid || o->price > best_bid_) best_bid_ = o->price;
        } else {
            ++ask_orders_;
            if (best_ask_ == no_ask() || o->price < best_ask_) best_ask_ = o->price;
        }
    }

    // Unlink a resting order (cancel or full fill). O(1) unlink; the cursor
    // rescans outward only when the *best* level just emptied.
    void remove(Order* o) noexcept {
        Level& lv = level_at(o->side, o->price);
        lv.remove(o);
        if (o->side == Side::Buy) {
            --bid_orders_;
            if (lv.empty() && o->price == best_bid_) advance_bid();
        } else {
            --ask_orders_;
            if (lv.empty() && o->price == best_ask_) advance_ask();
        }
    }

    std::uint64_t bid_orders() const noexcept { return bid_orders_; }
    std::uint64_t ask_orders() const noexcept { return ask_orders_; }

private:
    static constexpr Price kNoBid = 0;
    Price no_ask() const noexcept { return static_cast<Price>(max_tick_ + 1); }

    void advance_bid() noexcept {
        if (bid_orders_ == 0) { best_bid_ = kNoBid; return; }
        while (best_bid_ > 0 && bids_[static_cast<std::size_t>(best_bid_)].empty())
            --best_bid_;
    }

    void advance_ask() noexcept {
        if (ask_orders_ == 0) { best_ask_ = no_ask(); return; }
        while (best_ask_ <= max_tick_ && asks_[static_cast<std::size_t>(best_ask_)].empty())
            ++best_ask_;
    }

    Price max_tick_;
    std::vector<Level> bids_;
    std::vector<Level> asks_;
    Price best_bid_ = kNoBid;
    Price best_ask_;
    std::uint64_t bid_orders_ = 0;
    std::uint64_t ask_orders_ = 0;
};

} // namespace lob
