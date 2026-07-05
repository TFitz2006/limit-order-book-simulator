#pragma once
// engine.hpp — the rules.
// Public API: add_limit / add_market / cancel. Enforces price-time priority:
// an incoming order first matches against the best opposite level (price
// priority), consuming orders oldest-first within each level (time priority,
// FIFO from the level head), then any limit remainder rests.
//
// Events are emitted through a Handler supplied as a template parameter
// (compile-time callbacks — no std::function indirection in the hot path).
// Handler concept:
//   void on_ack(OrderId id);                       // order accepted
//   void on_fill(OrderId taker, OrderId maker, Price px, Qty qty, Side taker_side);
//   void on_cancel(OrderId id, Qty remaining);     // resting order removed /
//                                                  // market remainder expired
//   void on_reject(OrderId id);                    // invalid message
//
// Event semantics (documented, tested, and mirrored by the reference engine):
//   * A valid order is ack'ed first, then fills are emitted in match order.
//   * Fills execute at the RESTING order's price.
//   * A market order's unfilled remainder never rests: it is reported via
//     on_cancel(id, remainder).
//   * cancel() of an unknown/filled id is rejected (returns false).
//   * Duplicate ids, non-positive qty, and out-of-range prices are rejected.
//
// Debug builds (-DLOB_ENABLE_INVARIANTS) re-verify full book invariants after
// every operation: level totals match order sums, all qty > 0, cursors point
// at the true best levels, and best bid < best ask. These checks vanish in
// release builds.

#include <cstdint>
#include <stdexcept>
#include <string>

#include "book.hpp"
#include "flat_map.hpp"
#include "level.hpp"
#include "order.hpp"
#include "pool.hpp"

#if defined(LOB_ENABLE_INVARIANTS)
#define LOB_CHECK_INVARIANTS() check_invariants()
#else
#define LOB_CHECK_INVARIANTS() ((void)0)
#endif

namespace lob {

// No-op handler: lets the engine compile standalone and gives the optimizer
// license to delete all event plumbing.
struct NullHandler {
    void on_ack(OrderId) {}
    void on_fill(OrderId, OrderId, Price, Qty, Side) {}
    void on_cancel(OrderId, Qty) {}
    void on_reject(OrderId) {}
};

template <class Handler = NullHandler>
class Engine {
public:
    Engine(Price max_tick, std::size_t pool_capacity, Handler handler = Handler{})
        : book_(max_tick),
          pool_(pool_capacity),
          map_(pool_capacity),
          handler_(std::move(handler)) {}

    Handler& handler() noexcept { return handler_; }
    const Book& book() const noexcept { return book_; }

    Price best_bid() const noexcept { return book_.best_bid(); }
    Price best_ask() const noexcept { return book_.best_ask(); }
    bool has_bid() const noexcept { return book_.has_bid(); }
    bool has_ask() const noexcept { return book_.has_ask(); }

    std::int64_t depth_at(Side side, Price price) const noexcept {
        if (price < 1 || price > book_.max_tick()) return 0;
        return book_.level_at(side, price).total_qty;
    }

    // Limit order: match the marketable portion, rest the remainder.
    // Returns false only on rejection.
    bool add_limit(OrderId id, Side side, Price price, Qty qty) {
        if (!valid_new(id, qty) || price < 1 || price > book_.max_tick()) {
            handler_.on_reject(id);
            return false;
        }
        handler_.on_ack(id);
        Qty remaining = match(id, side, price, qty);
        if (remaining > 0) {
            Order* o = pool_.allocate();
            if (o == nullptr) {
                // Pool exhausted: remainder cannot rest. Report it as
                // cancelled so no quantity silently disappears.
                handler_.on_cancel(id, remaining);
            } else {
                o->id = id;
                o->side = side;
                o->price = price;
                o->qty = remaining;
                o->seq = ++seq_;
                book_.add(o);
                map_.insert(id, o);
            }
        }
        LOB_CHECK_INVARIANTS();
        return true;
    }

    // Market order: never rests; unfilled remainder is cancelled.
    bool add_market(OrderId id, Side side, Qty qty) {
        if (!valid_new(id, qty)) {
            handler_.on_reject(id);
            return false;
        }
        handler_.on_ack(id);
        const Price limit = (side == Side::Buy) ? book_.max_tick() : Price{1};
        Qty remaining = match(id, side, limit, qty);
        if (remaining > 0) handler_.on_cancel(id, remaining);
        LOB_CHECK_INVARIANTS();
        return true;
    }

    // Cancel a resting order by id. O(1): hash lookup -> intrusive unlink.
    bool cancel(OrderId id) {
        Order* o = map_.find(id);
        if (o == nullptr) {
            handler_.on_reject(id);
            return false;
        }
        const Qty remaining = o->qty;
        book_.remove(o);
        map_.erase(id);
        pool_.deallocate(o);
        handler_.on_cancel(id, remaining);
        LOB_CHECK_INVARIANTS();
        return true;
    }

    std::size_t open_orders() const noexcept { return map_.size(); }

#if defined(LOB_ENABLE_INVARIANTS)
    // Full-book sweep. O(max_tick) — debug builds only.
    void check_invariants() const {
        Price true_best_bid = 0;
        Price true_best_ask = book_.max_tick() + 1;
        std::uint64_t bid_orders = 0, ask_orders = 0;
        for (Price p = 1; p <= book_.max_tick(); ++p) {
            for (Side s : {Side::Buy, Side::Sell}) {
                const Level& lv = book_.level_at(s, p);
                std::int64_t sum = 0;
                std::uint32_t n = 0;
                std::uint64_t prev_seq = 0;
                for (const Order* o = lv.head; o != nullptr; o = o->next) {
                    invariant(o->qty > 0, "resting order has qty <= 0");
                    invariant(o->price == p, "order price != its level");
                    invariant(o->side == s, "order side != its book side");
                    invariant(o->seq > prev_seq, "FIFO seq order violated");
                    prev_seq = o->seq;
                    sum += o->qty;
                    ++n;
                }
                invariant(sum == lv.total_qty, "level total_qty mismatch");
                invariant(n == lv.count, "level count mismatch");
                if (n > 0) {
                    if (s == Side::Buy) { bid_orders += n; if (p > true_best_bid) true_best_bid = p; }
                    else { ask_orders += n; if (p < true_best_ask) true_best_ask = p; }
                }
            }
        }
        invariant(book_.best_bid() == true_best_bid, "best bid cursor stale");
        invariant(book_.best_ask() == true_best_ask, "best ask cursor stale");
        invariant(book_.bid_orders() == bid_orders, "bid order count mismatch");
        invariant(book_.ask_orders() == ask_orders, "ask order count mismatch");
        if (book_.has_bid() && book_.has_ask())
            invariant(book_.best_bid() < book_.best_ask(), "book is crossed (bid >= ask)");
        invariant(map_.size() == bid_orders + ask_orders, "id map size mismatch");
        invariant(pool_.in_use() == map_.size(), "pool in-use != open orders");
    }
#endif

private:
    bool valid_new(OrderId id, Qty qty) const noexcept {
        return id != 0 && id != ~OrderId(0) && qty > 0 && map_.find(id) == nullptr;
    }

    // Core matching loop. Walks opposite levels best-first (price priority),
    // consuming each level's FIFO from the head (time priority). Fills print
    // at the resting order's price. Returns the unmatched remainder.
    Qty match(OrderId taker_id, Side taker_side, Price limit, Qty qty) {
        if (taker_side == Side::Buy) {
            while (qty > 0 && book_.has_ask() && book_.best_ask() <= limit)
                qty = match_level(taker_id, taker_side, book_.best_ask(), qty);
        } else {
            while (qty > 0 && book_.has_bid() && book_.best_bid() >= limit)
                qty = match_level(taker_id, taker_side, book_.best_bid(), qty);
        }
        return qty;
    }

    Qty match_level(OrderId taker_id, Side taker_side, Price price, Qty qty) {
        Level& lv = book_.level_at(opposite(taker_side), price);
        while (qty > 0 && !lv.empty()) {
            Order* maker = lv.head;                       // oldest first
            const Qty fill = qty < maker->qty ? qty : maker->qty;
            handler_.on_fill(taker_id, maker->id, price, fill, taker_side);
            qty -= fill;
            if (fill == maker->qty) {
                const OrderId maker_id = maker->id;
                book_.remove(maker);                      // pops the head
                map_.erase(maker_id);
                pool_.deallocate(maker);
            } else {
                lv.reduce(maker, fill);                   // partial: stays at head
            }
        }
        return qty;
    }

#if defined(LOB_ENABLE_INVARIANTS)
    static void invariant(bool ok, const char* msg) {
        if (!ok) throw std::logic_error(std::string("LOB invariant violated: ") + msg);
    }
#endif

    Book book_;
    OrderPool pool_;
    OrderMap map_;
    Handler handler_;
    std::uint64_t seq_ = 0;
};

} // namespace lob
