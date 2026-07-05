#include "lob/book.hpp"
#include "lob/pool.hpp"
#include "test_framework.hpp"

using namespace lob;

namespace {
Order* mk(OrderPool& pool, OrderId id, Side side, Price px, Qty qty, std::uint64_t seq) {
    Order* o = pool.allocate();
    o->id = id; o->side = side; o->price = px; o->qty = qty; o->seq = seq;
    return o;
}
} // namespace

TEST_CASE("book: cursors track best bid/ask as levels fill and empty", "[book]") {
    OrderPool pool(16);
    Book book(1000);

    REQUIRE_FALSE(book.has_bid());
    REQUIRE_FALSE(book.has_ask());
    REQUIRE(book.best_ask() == 1001);  // sentinel = max_tick + 1
    REQUIRE(book.best_bid() == 0);     // sentinel = 0

    Order* b1 = mk(pool, 1, Side::Buy, 500, 10, 1);
    Order* b2 = mk(pool, 2, Side::Buy, 505, 10, 2);   // better bid
    Order* b3 = mk(pool, 3, Side::Buy, 490, 10, 3);   // worse bid
    book.add(b1);
    REQUIRE(book.best_bid() == 500);
    book.add(b2);
    REQUIRE(book.best_bid() == 505);   // cursor nudged inward
    book.add(b3);
    REQUIRE(book.best_bid() == 505);   // unchanged by worse price

    Order* a1 = mk(pool, 4, Side::Sell, 510, 10, 4);
    Order* a2 = mk(pool, 5, Side::Sell, 508, 10, 5);
    book.add(a1);
    book.add(a2);
    REQUIRE(book.best_ask() == 508);

    // Removing the best level rescans outward to the next non-empty level.
    book.remove(b2);
    REQUIRE(book.best_bid() == 500);
    book.remove(b1);
    REQUIRE(book.best_bid() == 490);
    book.remove(b3);
    REQUIRE_FALSE(book.has_bid());

    // Removing a non-best level leaves the cursor alone.
    book.remove(a1);
    REQUIRE(book.best_ask() == 508);
    book.remove(a2);
    REQUIRE_FALSE(book.has_ask());
}

TEST_CASE("book: multiple orders at one price share a level FIFO", "[book]") {
    OrderPool pool(8);
    Book book(100);
    Order* x = mk(pool, 1, Side::Sell, 50, 10, 1);
    Order* y = mk(pool, 2, Side::Sell, 50, 20, 2);
    book.add(x);
    book.add(y);
    const Level& lv = book.level_at(Side::Sell, 50);
    REQUIRE(lv.count == 2);
    REQUIRE(lv.total_qty == 30);
    REQUIRE(lv.head == x);  // earlier arrival keeps time priority
    REQUIRE(lv.tail == y);
    REQUIRE(book.best_ask() == 50);
}
