// test_differential.cpp — fast engine vs. obvious reference implementation.
// Feeds identical random message streams (realistic 60/30/10 mix) to the
// optimized engine and to the naive std::map matcher, and requires the two
// event streams to be exactly identical. This catches bugs no hand-written
// scenario imagined.

#include "lob/engine.hpp"
#include "lob/events.hpp"
#include "reference_engine.hpp"
#include "test_framework.hpp"

#include <cstdint>
#include <vector>

using namespace lob;

namespace {

struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed) : s(seed) {}
    std::uint64_t next() {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        return s;
    }
    std::uint64_t below(std::uint64_t n) { return next() % n; }
};

void run_differential(std::uint64_t seed, int n_messages) {
    constexpr Price kMaxTick = 2000;
    constexpr Price kMid = 1000;

    Engine<RecordingHandler> fast(kMaxTick, 1 << 14);
    ref::ReferenceEngine slow(kMaxTick);

    Rng rng(seed);
    std::vector<OrderId> live;  // superset of live ids (lazily pruned)
    OrderId next_id = 1;

    for (int i = 0; i < n_messages; ++i) {
        const std::uint64_t roll = rng.below(100);
        if (roll < 60 || live.empty()) {
            // Passive-ish add: random side, price near mid (sometimes crossing).
            const Side side = rng.below(2) == 0 ? Side::Buy : Side::Sell;
            const Price off = static_cast<Price>(rng.below(20));
            const Price px = side == Side::Buy
                ? static_cast<Price>(kMid + 5 - off)   // occasionally crosses
                : static_cast<Price>(kMid - 5 + off);
            const Qty qty = static_cast<Qty>(1 + rng.below(200));
            const OrderId id = next_id++;
            fast.add_limit(id, side, px, qty);
            slow.add_limit(id, side, px, qty);
            live.push_back(id);
        } else if (roll < 90) {
            // Cancel a random previously-seen id (may already be gone —
            // both engines must agree on the reject too).
            const std::size_t k = rng.below(live.size());
            const OrderId id = live[k];
            const bool a = fast.cancel(id);
            const bool b = slow.cancel(id);
            REQUIRE(a == b);
            live[k] = live.back();
            live.pop_back();
        } else {
            // Aggressive: market order.
            const Side side = rng.below(2) == 0 ? Side::Buy : Side::Sell;
            const Qty qty = static_cast<Qty>(1 + rng.below(400));
            const OrderId id = next_id++;
            fast.add_market(id, side, qty);
            slow.add_market(id, side, qty);
        }
    }

    REQUIRE(fast.handler().events.size() == slow.events().size());
    REQUIRE(fast.handler().events == slow.events());
    REQUIRE(fast.best_bid() == slow.best_bid());
    REQUIRE(fast.best_ask() == slow.best_ask());
}

} // namespace

TEST_CASE("differential: fast engine == reference on random streams", "[differential]") {
    // Several seeds; 20k messages each is plenty to shake out edge cases
    // while staying fast in debug builds with invariants on.
    for (std::uint64_t seed : {1ULL, 7ULL, 42ULL, 1234ULL, 987654321ULL})
        run_differential(seed, 20000);
}
