#include "lob/pool.hpp"
#include "test_framework.hpp"

#include <set>
#include <vector>

using namespace lob;

TEST_CASE("pool: allocate N, free all, re-allocate reuses the same slots", "[pool]") {
    constexpr std::size_t N = 64;
    OrderPool pool(N);
    REQUIRE(pool.capacity() == N);
    REQUIRE(pool.free_count() == N);

    std::vector<Order*> first;
    for (std::size_t i = 0; i < N; ++i) {
        Order* o = pool.allocate();
        REQUIRE(o != nullptr);
        first.push_back(o);
    }
    REQUIRE(pool.free_count() == 0);
    REQUIRE(pool.allocate() == nullptr);  // exhausted, no crash

    std::set<Order*> first_set(first.begin(), first.end());
    REQUIRE(first_set.size() == N);  // all distinct slots

    for (Order* o : first) pool.deallocate(o);
    REQUIRE(pool.free_count() == N);

    // Every re-allocation must come from the original storage (reuse).
    for (std::size_t i = 0; i < N; ++i) {
        Order* o = pool.allocate();
        REQUIRE(first_set.count(o) == 1);
    }
}

TEST_CASE("pool: allocate returns clean links", "[pool]") {
    OrderPool pool(4);
    Order* a = pool.allocate();
    a->next = a;  // dirty it
    a->prev = a;
    pool.deallocate(a);
    Order* b = pool.allocate();
    REQUIRE(b->next == nullptr);
    REQUIRE(b->prev == nullptr);
}

TEST_CASE("pool: interleaved alloc/free keeps counts consistent", "[pool]") {
    OrderPool pool(8);
    Order* a = pool.allocate();
    Order* b = pool.allocate();
    REQUIRE(pool.in_use() == 2);
    pool.deallocate(a);
    REQUIRE(pool.in_use() == 1);
    Order* c = pool.allocate();
    REQUIRE(c == a);  // LIFO free list reuses the most recently freed slot
    pool.deallocate(b);
    pool.deallocate(c);
    REQUIRE(pool.free_count() == 8);
}
