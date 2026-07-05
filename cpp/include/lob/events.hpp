#pragma once
// events.hpp — a concrete Handler that records events into a vector.
// Used by the tests (to assert exact event streams), the differential test
// (fast engine vs. reference must produce identical streams), and the
// pybind11 bindings (Python drains events in batches instead of paying a
// Python-call per fill).

#include <cstdint>
#include <vector>

#include "order.hpp"

namespace lob {

enum class EventType : std::uint8_t { Ack = 0, Fill = 1, Cancel = 2, Reject = 3 };

struct Event {
    EventType type;
    OrderId id = 0;        // Fill: taker id. Otherwise: the order's id.
    OrderId other = 0;     // Fill: maker (resting) id.
    Price price = 0;       // Fill: execution price (resting order's price).
    Qty qty = 0;           // Fill: fill qty. Cancel: remaining qty removed.
    Side side = Side::Buy; // Fill: taker side.

    bool operator==(const Event&) const = default;
};

struct RecordingHandler {
    std::vector<Event> events;

    void on_ack(OrderId id) {
        events.push_back({EventType::Ack, id, 0, 0, 0, Side::Buy});
    }
    void on_fill(OrderId taker, OrderId maker, Price px, Qty qty, Side taker_side) {
        events.push_back({EventType::Fill, taker, maker, px, qty, taker_side});
    }
    void on_cancel(OrderId id, Qty remaining) {
        events.push_back({EventType::Cancel, id, 0, 0, remaining, Side::Buy});
    }
    void on_reject(OrderId id) {
        events.push_back({EventType::Reject, id, 0, 0, 0, Side::Buy});
    }
};

} // namespace lob
