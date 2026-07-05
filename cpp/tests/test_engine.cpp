// test_engine.cpp — scenario tests for the matching engine.
// Every scenario from the README's correctness list, each with a
// hand-computed expected outcome. Built in Debug, LOB_ENABLE_INVARIANTS
// re-verifies the whole book after every operation inside these tests.

#include "lob/engine.hpp"
#include "lob/events.hpp"
#include "test_framework.hpp"

#include <vector>

using namespace lob;

namespace {

using TestEngine = Engine<RecordingHandler>;

std::vector<Event> fills_of(const std::vector<Event>& evs) {
    std::vector<Event> out;
    for (const Event& e : evs)
        if (e.type == EventType::Fill) out.push_back(e);
    return out;
}

TestEngine make_engine() { return TestEngine(/*max_tick=*/10000, /*pool=*/1024); }

} // namespace

TEST_CASE("limit order rests; ack emitted; book state updates", "[engine]") {
    auto eng = make_engine();
    REQUIRE(eng.add_limit(1, Side::Buy, 5000, 100));
    REQUIRE(eng.best_bid() == 5000);
    REQUIRE(eng.depth_at(Side::Buy, 5000) == 100);
    REQUIRE(eng.open_orders() == 1);
    REQUIRE(eng.handler().events == std::vector<Event>{
        {EventType::Ack, 1, 0, 0, 0, Side::Buy}});
}

TEST_CASE("worked example: market buy 250 sweeps 50.02 FIFO, never touches 50.03",
          "[engine][priority]") {
    // Asks: 3 orders at 5002 (t1<t2<t3, 100 each) and 1 at 5003 (100).
    auto eng = make_engine();
    eng.add_limit(1, Side::Sell, 5002, 100);  // t1
    eng.add_limit(2, Side::Sell, 5002, 100);  // t2
    eng.add_limit(3, Side::Sell, 5002, 100);  // t3
    eng.add_limit(4, Side::Sell, 5003, 100);
    eng.handler().events.clear();

    eng.add_market(99, Side::Buy, 250);

    REQUIRE(eng.handler().events == std::vector<Event>{
        {EventType::Ack, 99, 0, 0, 0, Side::Buy},
        {EventType::Fill, 99, 1, 5002, 100, Side::Buy},  // t1 first (time priority)
        {EventType::Fill, 99, 2, 5002, 100, Side::Buy},  // then t2
        {EventType::Fill, 99, 3, 5002, 50, Side::Buy},   // 50 of t3
    });
    REQUIRE(eng.depth_at(Side::Sell, 5002) == 50);   // t3 has 50 left resting
    REQUIRE(eng.depth_at(Side::Sell, 5003) == 100);  // untouched (price priority)
    REQUIRE(eng.best_ask() == 5002);
}

TEST_CASE("partial fill sweeping multiple price levels", "[engine][sweep]") {
    auto eng = make_engine();
    eng.add_limit(1, Side::Sell, 5001, 30);
    eng.add_limit(2, Side::Sell, 5002, 40);
    eng.add_limit(3, Side::Sell, 5003, 50);
    eng.handler().events.clear();

    // Crossing limit buy for 100 @ 5002: sweeps 5001 fully, 5002 fully,
    // stops at 5003 (above its limit), remainder 30 rests as the new bid.
    REQUIRE(eng.add_limit(10, Side::Buy, 5002, 100));

    REQUIRE(fills_of(eng.handler().events) == std::vector<Event>{
        {EventType::Fill, 10, 1, 5001, 30, Side::Buy},
        {EventType::Fill, 10, 2, 5002, 40, Side::Buy},
    });
    REQUIRE(eng.best_bid() == 5002);
    REQUIRE(eng.depth_at(Side::Buy, 5002) == 30);
    REQUIRE(eng.depth_at(Side::Sell, 5003) == 50);
    REQUIRE(eng.best_ask() == 5003);
}

TEST_CASE("cancel of a partially-filled order removes only the remainder",
          "[engine][cancel]") {
    auto eng = make_engine();
    eng.add_limit(1, Side::Sell, 5002, 100);
    eng.add_market(2, Side::Buy, 40);  // order 1 now has 60 left
    REQUIRE(eng.depth_at(Side::Sell, 5002) == 60);
    eng.handler().events.clear();

    REQUIRE(eng.cancel(1));
    REQUIRE(eng.handler().events == std::vector<Event>{
        {EventType::Cancel, 1, 0, 0, 60, Side::Buy}});  // remaining = 60
    REQUIRE_FALSE(eng.has_ask());
    REQUIRE(eng.open_orders() == 0);
}

TEST_CASE("market order into an empty book: no crash, remainder cancelled",
          "[engine][edge]") {
    auto eng = make_engine();
    REQUIRE(eng.add_market(1, Side::Buy, 500));
    REQUIRE(eng.handler().events == std::vector<Event>{
        {EventType::Ack, 1, 0, 0, 0, Side::Buy},
        {EventType::Cancel, 1, 0, 0, 500, Side::Buy},  // nothing to hit
    });
    REQUIRE(eng.open_orders() == 0);
}

TEST_CASE("market order into a thin book: fills what exists, never over-fills",
          "[engine][edge]") {
    auto eng = make_engine();
    eng.add_limit(1, Side::Sell, 5002, 30);
    eng.handler().events.clear();

    eng.add_market(2, Side::Buy, 100);
    REQUIRE(eng.handler().events == std::vector<Event>{
        {EventType::Ack, 2, 0, 0, 0, Side::Buy},
        {EventType::Fill, 2, 1, 5002, 30, Side::Buy},
        {EventType::Cancel, 2, 0, 0, 70, Side::Buy},  // 70 unfilled, expired
    });
    REQUIRE_FALSE(eng.has_ask());
}

TEST_CASE("time priority preserved within a level after cancels", "[engine][priority]") {
    auto eng = make_engine();
    eng.add_limit(1, Side::Sell, 5002, 10);  // oldest
    eng.add_limit(2, Side::Sell, 5002, 20);
    eng.add_limit(3, Side::Sell, 5002, 30);
    eng.add_limit(4, Side::Sell, 5002, 40);  // newest
    REQUIRE(eng.cancel(1));  // cancel head
    REQUIRE(eng.cancel(3));  // cancel middle
    eng.handler().events.clear();

    // Remaining FIFO must be 2 then 4.
    eng.add_market(9, Side::Buy, 60);
    REQUIRE(fills_of(eng.handler().events) == std::vector<Event>{
        {EventType::Fill, 9, 2, 5002, 20, Side::Buy},
        {EventType::Fill, 9, 4, 5002, 40, Side::Buy},
    });
}

TEST_CASE("crossing limit acts aggressive, remainder rests at its limit",
          "[engine][crossing]") {
    auto eng = make_engine();
    eng.add_limit(1, Side::Buy, 5000, 50);
    eng.add_limit(2, Side::Buy, 4999, 50);
    eng.handler().events.clear();

    // Sell limit at 4999 crosses both bids (5000 first — better price),
    // then 20 rests on the ask side at 4999.
    REQUIRE(eng.add_limit(3, Side::Sell, 4999, 120));

    REQUIRE(eng.handler().events == std::vector<Event>{
        {EventType::Ack, 3, 0, 0, 0, Side::Buy},
        {EventType::Fill, 3, 1, 5000, 50, Side::Sell},  // fills at resting price
        {EventType::Fill, 3, 2, 4999, 50, Side::Sell},
    });
    REQUIRE_FALSE(eng.has_bid());
    REQUIRE(eng.best_ask() == 4999);
    REQUIRE(eng.depth_at(Side::Sell, 4999) == 20);
}

TEST_CASE("crossing limit that fully fills does not rest", "[engine][crossing]") {
    auto eng = make_engine();
    eng.add_limit(1, Side::Sell, 5002, 100);
    REQUIRE(eng.add_limit(2, Side::Buy, 5005, 100));  // priced through the ask
    REQUIRE_FALSE(eng.has_bid());
    REQUIRE_FALSE(eng.has_ask());
    REQUIRE(eng.open_orders() == 0);
}

TEST_CASE("rejects: duplicate id, zero/negative qty, out-of-range price, bad cancel",
          "[engine][validation]") {
    auto eng = make_engine();
    REQUIRE(eng.add_limit(1, Side::Buy, 5000, 100));

    REQUIRE_FALSE(eng.add_limit(1, Side::Sell, 5002, 10));   // duplicate id
    REQUIRE_FALSE(eng.add_limit(2, Side::Buy, 5000, 0));     // zero qty
    REQUIRE_FALSE(eng.add_limit(3, Side::Buy, 5000, -5));    // negative qty
    REQUIRE_FALSE(eng.add_limit(4, Side::Buy, 0, 10));       // price below range
    REQUIRE_FALSE(eng.add_limit(5, Side::Buy, 999999, 10));  // price above range
    REQUIRE_FALSE(eng.add_limit(0, Side::Buy, 5000, 10));    // reserved id
    REQUIRE_FALSE(eng.add_market(6, Side::Sell, 0));         // zero qty market
    REQUIRE_FALSE(eng.cancel(42));                            // unknown id

    // Book untouched by all the rejects.
    REQUIRE(eng.best_bid() == 5000);
    REQUIRE(eng.depth_at(Side::Buy, 5000) == 100);
    REQUIRE(eng.open_orders() == 1);

    // Id becomes reusable once the order is gone.
    REQUIRE(eng.cancel(1));
    REQUIRE(eng.add_limit(1, Side::Buy, 5000, 25));
}

TEST_CASE("aggressive order consuming the whole book leaves clean sentinels",
          "[engine][edge]") {
    auto eng = make_engine();
    eng.add_limit(1, Side::Buy, 5000, 10);
    eng.add_limit(2, Side::Buy, 4999, 10);
    eng.add_market(3, Side::Sell, 100);  // eats both bids, remainder cancelled
    REQUIRE_FALSE(eng.has_bid());
    REQUIRE(eng.best_bid() == 0);
    // A new bid re-establishes the cursor.
    eng.add_limit(4, Side::Buy, 4980, 5);
    REQUIRE(eng.best_bid() == 4980);
}

TEST_CASE("pool exhaustion: matched portion executes, remainder reported cancelled",
          "[engine][edge]") {
    Engine<RecordingHandler> eng(1000, /*pool_capacity=*/2);
    REQUIRE(eng.add_limit(1, Side::Buy, 500, 10));
    REQUIRE(eng.add_limit(2, Side::Buy, 499, 10));
    eng.handler().events.clear();

    // Pool is full: this passive order can't rest.
    REQUIRE(eng.add_limit(3, Side::Sell, 600, 10));
    REQUIRE(eng.handler().events == std::vector<Event>{
        {EventType::Ack, 3, 0, 0, 0, Side::Buy},
        {EventType::Cancel, 3, 0, 0, 10, Side::Buy},
    });
    REQUIRE(eng.open_orders() == 2);
}
