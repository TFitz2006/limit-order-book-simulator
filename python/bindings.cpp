// bindings.cpp — pybind11 glue: expose the C++ engine to Python.
// The Python sim drives the engine and drains events in batches (a list of
// tuples per drain) instead of paying a Python callback per fill — the
// engine's hot path stays pure C++.

#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include "lob/engine.hpp"
#include "lob/events.hpp"

namespace py = pybind11;
using namespace lob;

namespace {

class PyEngine {
public:
    PyEngine(Price max_tick, std::size_t pool_capacity)
        : eng_(max_tick, pool_capacity) {}

    bool add_limit(OrderId id, int side, Price price, Qty qty) {
        return eng_.add_limit(id, to_side(side), price, qty);
    }
    bool add_market(OrderId id, int side, Qty qty) {
        return eng_.add_market(id, to_side(side), qty);
    }
    bool cancel(OrderId id) { return eng_.cancel(id); }

    // -1 when the side is empty (friendlier than C++ sentinels in Python).
    Price best_bid() const { return eng_.has_bid() ? eng_.best_bid() : -1; }
    Price best_ask() const { return eng_.has_ask() ? eng_.best_ask() : -1; }
    std::int64_t depth_at(int side, Price price) const {
        return eng_.depth_at(to_side(side), price);
    }
    std::size_t open_orders() const { return eng_.open_orders(); }

    // Drain pending events as tuples:
    //   (type, id, other, price, qty, side)
    // type: 0=ack 1=fill 2=cancel 3=reject
    // fill: id=taker, other=maker, price=exec px, qty=fill qty, side=taker side
    // cancel: qty = remaining removed
    std::vector<std::tuple<int, OrderId, OrderId, Price, Qty, int>> drain_events() {
        std::vector<std::tuple<int, OrderId, OrderId, Price, Qty, int>> out;
        out.reserve(eng_.handler().events.size());
        for (const Event& e : eng_.handler().events)
            out.emplace_back(static_cast<int>(e.type), e.id, e.other, e.price, e.qty,
                             static_cast<int>(e.side));
        eng_.handler().events.clear();
        return out;
    }

private:
    static Side to_side(int s) { return s == 0 ? Side::Buy : Side::Sell; }
    Engine<RecordingHandler> eng_;
};

} // namespace

PYBIND11_MODULE(lob_engine, m) {
    m.doc() = "C++ limit order book matching engine (price-time priority)";
    m.attr("BUY") = 0;
    m.attr("SELL") = 1;
    m.attr("EV_ACK") = 0;
    m.attr("EV_FILL") = 1;
    m.attr("EV_CANCEL") = 2;
    m.attr("EV_REJECT") = 3;

    py::class_<PyEngine>(m, "Engine")
        .def(py::init<Price, std::size_t>(), py::arg("max_tick"), py::arg("pool_capacity"))
        .def("add_limit", &PyEngine::add_limit, py::arg("id"), py::arg("side"),
             py::arg("price"), py::arg("qty"))
        .def("add_market", &PyEngine::add_market, py::arg("id"), py::arg("side"),
             py::arg("qty"))
        .def("cancel", &PyEngine::cancel, py::arg("id"))
        .def("best_bid", &PyEngine::best_bid)
        .def("best_ask", &PyEngine::best_ask)
        .def("depth_at", &PyEngine::depth_at, py::arg("side"), py::arg("price"))
        .def("open_orders", &PyEngine::open_orders)
        .def("drain_events", &PyEngine::drain_events);
}
