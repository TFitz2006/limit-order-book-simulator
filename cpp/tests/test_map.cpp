#include "lob/flat_map.hpp"
#include "test_framework.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

using namespace lob;

TEST_CASE("flat map: insert/find/erase basics", "[map]") {
    OrderMap m(4);
    Order a, b;
    REQUIRE(m.insert(1, &a));
    REQUIRE(m.insert(2, &b));
    REQUIRE_FALSE(m.insert(1, &b));  // duplicate rejected
    REQUIRE(m.find(1) == &a);
    REQUIRE(m.find(2) == &b);
    REQUIRE(m.find(3) == nullptr);
    REQUIRE(m.erase(1));
    REQUIRE_FALSE(m.erase(1));       // already gone
    REQUIRE(m.find(1) == nullptr);
    REQUIRE(m.size() == 1);
}

TEST_CASE("flat map: survives growth, tombstones, and probe chains", "[map]") {
    OrderMap m(4);  // deliberately tiny: forces many rehashes
    std::vector<Order> storage(5000);
    std::unordered_map<OrderId, Order*> shadow;

    // Deterministic pseudo-random workload of inserts and erases.
    std::uint64_t rng = 42;
    auto next = [&rng]() {
        rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
        return rng;
    };

    for (int i = 0; i < 20000; ++i) {
        OrderId id = (next() % 4000) + 1;
        if (next() % 2 == 0) {
            Order* v = &storage[id];
            bool inserted = m.insert(id, v);
            bool expected = shadow.emplace(id, v).second;
            REQUIRE(inserted == expected);
        } else {
            bool erased = m.erase(id);
            bool expected = shadow.erase(id) > 0;
            REQUIRE(erased == expected);
        }
    }

    REQUIRE(m.size() == shadow.size());
    for (const auto& [id, v] : shadow) REQUIRE(m.find(id) == v);
}
