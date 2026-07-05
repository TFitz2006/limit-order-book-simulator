# Limit Order Book Simulator & Market-Making Strategy

High-performance limit order book (LOB) and matching engine in **C++20**, with a **Python** simulation harness for benchmarking market-making strategies. Built as a quant-recruiting portfolio project — the two headline outputs are (1) a defensible sustained-throughput number (msgs/sec) and (2) a PnL-variance-reduction number for inventory-aware quoting vs. naive symmetric quoting.

## Goals

1. Correct price–time priority matching engine supporting **limit, market, and cancel** (modify as stretch).
2. Sustained throughput benchmark on realistic message mix, with p50/p99 per-op latency.
3. Poisson order-flow simulator + two market-making strategies:
   - Naive symmetric quoting (baseline)
   - Inventory-aware quote skewing (simplified Avellaneda–Stoikov)
4. Reproducible results: benchmark methodology, seeds, and hardware documented in README.

## Architecture

```
orderbook/
├── cpp/
│   ├── include/lob/
│   │   ├── order.hpp          # Order struct: id, side, price (int ticks), qty, timestamps
│   │   ├── level.hpp          # Price level: intrusive doubly-linked FIFO of orders
│   │   ├── book.hpp           # Book: contiguous vector of levels indexed by tick + best bid/ask cursors
│   │   ├── engine.hpp         # Matching engine: add/cancel/market, fills, event callbacks
│   │   └── pool.hpp           # Fixed-size object pool allocator (no new/delete in hot path)
│   ├── src/                   # Implementations
│   ├── tests/                 # Catch2 or GoogleTest unit tests
│   └── bench/                 # Google Benchmark harness + message generator
├── python/
│   ├── bindings.cpp           # pybind11 module exposing the engine
│   ├── sim/
│   │   ├── flow.py            # Poisson arrivals, mid-price random walk, order mix generator
│   │   ├── strategies.py      # SymmetricMM, AvellanedaStoikovMM
│   │   └── run.py             # Multi-seed experiment runner → CSV of PnL, inventory, drawdown
│   └── analysis.ipynb         # Plots: PnL distributions, inventory over time, variance comparison
├── CMakeLists.txt             # C++20, -O3 -march=native; targets: lib, tests, bench, pybind module
└── README.md
```

## Key design constraints

- **Price levels:** contiguous `std::vector` indexed by integer tick over a bounded price range (not `std::map`) — O(1) level access, cache-friendly scans for best bid/ask.
- **Time priority:** intrusive doubly-linked list per level; FIFO fills; O(1) cancel via order-ID → node-pointer open-addressing hash map.
- **No heap allocation in the hot path:** pre-allocated object pools for orders and nodes.
- **Prices are integer ticks, quantities are integers.** No floats inside the engine.
- **Engine emits fill/ack/cancel events via callback** so the Python sim can consume them.

## Correctness tests (must pass before any benchmarking)

- Partial fills sweeping multiple price levels
- Cancel of a partially-filled order
- Market order against an empty/thin book
- Time priority preserved within a level after cancels
- Crossing limit order behaves as aggressive (matches, remainder rests)
- Invariants checked after every op in debug builds: sorted levels, non-negative qty, bid < ask

## Benchmark spec (FILL #1)

- Message mix: **~60% adds / 30% cancels / 10% aggressive (marketable)** — approximate real feed proportions.
- Report: sustained msgs/sec over ≥10M messages, plus p50/p99 latency per op type.
- Record hardware, compiler flags, and mix in results table. Target: single-digit millions msgs/sec sustained on a laptop.

## Simulation spec (FILL #2)

- Poisson order arrivals around a random-walk mid; parameterized intensity, spread, order-size distribution.
- Run **100 seeds × both strategies**, identical flow per seed pair. Output per run: total PnL, PnL variance across seeds, mean/max |inventory|, max drawdown.
- Headline stat: **% reduction in PnL variance** for A–S skewing vs. symmetric quoting.

## Milestones

1. **Week 1:** Engine + full test suite green.
2. **Week 2:** Benchmark harness, profile (`perf`), optimize, lock in throughput number.
3. **Week 3:** pybind11 bindings, simulator, both strategies, 100-seed experiment, lock in variance number.
4. **Week 4:** Plots, results tables, polished README with architecture diagram and methodology.

## Non-goals

- No networking, no real exchange feeds, no persistence, no GUI. Single-threaded engine is fine (state it explicitly; a multi-threaded/sharded design discussion belongs in the README, not the code).
