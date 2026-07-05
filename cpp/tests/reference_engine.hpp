#pragma once
// reference_engine.hpp — the "obvious" matcher: std::map + std::deque.
// Slow, allocation-heavy, and clearly correct. The differential test feeds
// identical random message streams to this and to the fast engine and
// asserts byte-identical event streams. If they ever diverge, the fast
// engine has a bug. (Test-only code: never benchmarked, never shipped.)

#include <cstdint>
#include <deque>
#include <map>
#include <unordered_map>

#include "lob/events.hpp"
#include "lob/order.hpp"

namespace lob::ref {

class ReferenceEngine {
public:
    explicit ReferenceEngine(Price max_tick) : max_tick_(max_tick) {}

    std::vector<Event>& events() { return handler_.events; }

    bool add_limit(OrderId id, Side side, Price price, Qty qty) {
        if (!valid_new(id, qty) || price < 1 || price > max_tick_) {
            handler_.on_reject(id);
            return false;
        }
        handler_.on_ack(id);
        Qty remaining = match(id, side, price, qty);
        if (remaining > 0) rest(id, side, price, remaining);
        return true;
    }

    bool add_market(OrderId id, Side side, Qty qty) {
        if (!valid_new(id, qty)) {
            handler_.on_reject(id);
            return false;
        }
        handler_.on_ack(id);
        const Price limit = (side == Side::Buy) ? max_tick_ : Price{1};
        Qty remaining = match(id, side, limit, qty);
        if (remaining > 0) handler_.on_cancel(id, remaining);
        return true;
    }

    bool cancel(OrderId id) {
        auto it = index_.find(id);
        if (it == index_.end()) {
            handler_.on_reject(id);
            return false;
        }
        auto [side, price] = it->second;
        auto& level = (side == Side::Buy ? bids_ : asks_)[price];
        for (auto lit = level.begin(); lit != level.end(); ++lit) {
            if (lit->id == id) {
                handler_.on_cancel(id, lit->qty);
                level.erase(lit);
                break;
            }
        }
        if (level.empty()) (side == Side::Buy ? bids_ : asks_).erase(price);
        index_.erase(it);
        return true;
    }

    Price best_bid() const { return bids_.empty() ? 0 : bids_.rbegin()->first; }
    Price best_ask() const { return asks_.empty() ? max_tick_ + 1 : asks_.begin()->first; }

private:
    struct RestingOrder { OrderId id; Qty qty; };

    bool valid_new(OrderId id, Qty qty) const {
        return id != 0 && id != ~OrderId(0) && qty > 0 && index_.find(id) == index_.end();
    }

    Qty match(OrderId taker_id, Side taker_side, Price limit, Qty qty) {
        if (taker_side == Side::Buy) {
            while (qty > 0 && !asks_.empty() && asks_.begin()->first <= limit)
                qty = match_level(taker_id, taker_side, asks_.begin()->first, qty);
        } else {
            while (qty > 0 && !bids_.empty() && bids_.rbegin()->first >= limit)
                qty = match_level(taker_id, taker_side, bids_.rbegin()->first, qty);
        }
        return qty;
    }

    Qty match_level(OrderId taker_id, Side taker_side, Price price, Qty qty) {
        auto& book = (taker_side == Side::Buy) ? asks_ : bids_;
        auto& level = book[price];
        while (qty > 0 && !level.empty()) {
            RestingOrder& maker = level.front();
            const Qty fill = qty < maker.qty ? qty : maker.qty;
            handler_.on_fill(taker_id, maker.id, price, fill, taker_side);
            qty -= fill;
            maker.qty -= fill;
            if (maker.qty == 0) {
                index_.erase(maker.id);
                level.pop_front();
            }
        }
        if (level.empty()) book.erase(price);
        return qty;
    }

    void rest(OrderId id, Side side, Price price, Qty qty) {
        (side == Side::Buy ? bids_ : asks_)[price].push_back({id, qty});
        index_[id] = {side, price};
    }

    Price max_tick_;
    std::map<Price, std::deque<RestingOrder>> bids_;
    std::map<Price, std::deque<RestingOrder>> asks_;
    std::unordered_map<OrderId, std::pair<Side, Price>> index_;
    RecordingHandler handler_;
};

} // namespace lob::ref
