"""test_bindings.py — cross-check the pybind11 binding against the C++ tests.

Replays the same hand-computed scenarios that the C++ suite verifies; if the
fills coming back through Python are identical, the binding didn't distort
engine behavior. Runs with plain asserts (no pytest dependency):

    python3 test_bindings.py
"""

import glob
import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
for pattern in ("build", "build-*"):
    for d in glob.glob(os.path.join(_HERE, "..", "..", pattern)):
        if glob.glob(os.path.join(d, "lob_engine*")):
            sys.path.insert(0, os.path.abspath(d))

import lob_engine as lob  # noqa: E402

ACK, FILL, CANCEL, REJECT = lob.EV_ACK, lob.EV_FILL, lob.EV_CANCEL, lob.EV_REJECT
BUY, SELL = lob.BUY, lob.SELL


def test_worked_example():
    """Market buy 250 sweeps 50.02 in FIFO order, never touches 50.03."""
    eng = lob.Engine(max_tick=10000, pool_capacity=1024)
    eng.add_limit(1, SELL, 5002, 100)
    eng.add_limit(2, SELL, 5002, 100)
    eng.add_limit(3, SELL, 5002, 100)
    eng.add_limit(4, SELL, 5003, 100)
    eng.drain_events()

    eng.add_market(99, BUY, 250)
    assert eng.drain_events() == [
        (ACK, 99, 0, 0, 0, BUY),
        (FILL, 99, 1, 5002, 100, BUY),
        (FILL, 99, 2, 5002, 100, BUY),
        (FILL, 99, 3, 5002, 50, BUY),
    ]
    assert eng.depth_at(SELL, 5002) == 50
    assert eng.depth_at(SELL, 5003) == 100
    assert eng.best_ask() == 5002


def test_crossing_limit_and_rest():
    eng = lob.Engine(max_tick=10000, pool_capacity=1024)
    eng.add_limit(1, BUY, 5000, 50)
    eng.add_limit(2, BUY, 4999, 50)
    eng.drain_events()

    eng.add_limit(3, SELL, 4999, 120)
    assert eng.drain_events() == [
        (ACK, 3, 0, 0, 0, BUY),
        (FILL, 3, 1, 5000, 50, SELL),
        (FILL, 3, 2, 4999, 50, SELL),
    ]
    assert eng.best_bid() == -1
    assert eng.best_ask() == 4999
    assert eng.depth_at(SELL, 4999) == 20


def test_cancel_partial_and_empty_book_market():
    eng = lob.Engine(max_tick=10000, pool_capacity=1024)
    eng.add_limit(1, SELL, 5002, 100)
    eng.add_market(2, BUY, 40)
    eng.drain_events()
    assert eng.cancel(1)
    assert eng.drain_events() == [(CANCEL, 1, 0, 0, 60, BUY)]

    eng.add_market(3, BUY, 500)  # empty book: full remainder cancelled
    assert eng.drain_events() == [
        (ACK, 3, 0, 0, 0, BUY),
        (CANCEL, 3, 0, 0, 500, BUY),
    ]


def test_rejects():
    eng = lob.Engine(max_tick=1000, pool_capacity=64)
    assert eng.add_limit(1, BUY, 500, 10)
    assert not eng.add_limit(1, BUY, 500, 10)   # duplicate id
    assert not eng.add_limit(2, BUY, 0, 10)     # bad price
    assert not eng.add_limit(3, BUY, 500, 0)    # bad qty
    assert not eng.cancel(42)                    # unknown id
    events = eng.drain_events()
    assert [e[0] for e in events] == [ACK, REJECT, REJECT, REJECT, REJECT]


if __name__ == "__main__":
    for fn in (test_worked_example, test_crossing_limit_and_rest,
               test_cancel_partial_and_empty_book_market, test_rejects):
        fn()
        print(f"ok: {fn.__name__}")
    print("all binding cross-checks passed")
