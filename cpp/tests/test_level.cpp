#include "lob/level.hpp"
#include "test_framework.hpp"

#include <vector>

using namespace lob;

namespace {
Order make(OrderId id, Qty qty) {
    Order o;
    o.id = id;
    o.qty = qty;
    o.price = 100;
    return o;
}
} // namespace

TEST_CASE("level: append preserves FIFO order, head is oldest", "[level]") {
    Level lv;
    Order a = make(1, 10), b = make(2, 20), c = make(3, 30);
    lv.push_back(&a);
    lv.push_back(&b);
    lv.push_back(&c);

    REQUIRE(lv.count == 3);
    REQUIRE(lv.total_qty == 60);
    REQUIRE(lv.head == &a);   // oldest
    REQUIRE(lv.tail == &c);   // newest
    REQUIRE(a.next == &b);
    REQUIRE(b.next == &c);
    REQUIRE(c.prev == &b);

    // Pop from head yields oldest-first (time priority).
    std::vector<OrderId> popped;
    while (!lv.empty()) {
        Order* h = lv.head;
        popped.push_back(h->id);
        lv.remove(h);
    }
    REQUIRE(popped == std::vector<OrderId>{1, 2, 3});
    REQUIRE(lv.total_qty == 0);
    REQUIRE(lv.tail == nullptr);
}

TEST_CASE("level: remove from middle keeps links and totals intact", "[level]") {
    Level lv;
    Order a = make(1, 10), b = make(2, 20), c = make(3, 30);
    lv.push_back(&a);
    lv.push_back(&b);
    lv.push_back(&c);

    lv.remove(&b);  // O(1) removal given the node pointer
    REQUIRE(lv.count == 2);
    REQUIRE(lv.total_qty == 40);
    REQUIRE(a.next == &c);
    REQUIRE(c.prev == &a);
    REQUIRE(b.next == nullptr);
    REQUIRE(b.prev == nullptr);

    lv.remove(&a);
    REQUIRE(lv.head == &c);
    REQUIRE(lv.tail == &c);
    lv.remove(&c);
    REQUIRE(lv.empty());
}

TEST_CASE("level: reduce adjusts order and level totals together", "[level]") {
    Level lv;
    Order a = make(1, 100);
    lv.push_back(&a);
    lv.reduce(&a, 30);
    REQUIRE(a.qty == 70);
    REQUIRE(lv.total_qty == 70);
    REQUIRE(lv.count == 1);
}
