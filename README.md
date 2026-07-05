# Limit Order Book Simulator & Market-Making Strategy

![CI](https://github.com/TFitz2006/limit-order-book-simulator/actions/workflows/ci.yml/badge.svg) ![C++20](https://img.shields.io/badge/C%2B%2B-20-blue) ![License: MIT](https://img.shields.io/badge/License-MIT-green)

A high-performance limit order book (LOB) and matching engine in **C++20**, with a **Python** simulation harness (via pybind11) for benchmarking market-making strategies. Spec: [`ReadMELimitOrderBook.md`](ReadMELimitOrderBook.md) · design rationale: [`PROJECT_PLAN.md`](PROJECT_PLAN.md).

## Headline results

| # | Metric | Result |
|---|--------|--------|
| 1 | **Sustained throughput** | **9.4M msgs/sec** over 10M messages (60% adds / 30% cancels / 10% aggressive), p50 add latency **83 ns** |
| 2 | **PnL variance reduction** | **97.8%** for inventory-aware (Avellaneda–Stoikov) quoting vs. naive symmetric quoting, across 100 paired seeds |

### Benchmark detail (Headline #1)

10,000,000 messages, fixed seed 42, single-threaded, Release build, Apple M1 Pro:

| op | share | p50 (ns) | p99 (ns) | p99.9 (ns) |
|----|-------|----------|----------|------------|
| add | 60.0% | 83 | 250 | 333 |
| cancel | 30.0% | 167 | 459 | 625 |
| aggressive | 10.0% | 208 | 1,000 | 1,334 |

Sustained: **9.42M msgs/sec** (3,961,523 fills emitted). Full output in [`results/benchmark_native.txt`](results/benchmark_native.txt).

**Hardware / flags:** Apple M1 Pro (8 cores, 16 GB), macOS 15.0.1, Apple clang 16.0.0, `-O3` (+ `-march=native` where the compiler supports it), C++20. These numbers aren't portable across machines — the mix, seed, compiler, and hardware are recorded here precisely so the number is defensible. Latency is sampled every 8th op with `steady_clock`; a calibration pass reports the ~2.6 ns/draw message-generator overhead included in per-op timings. Cross-check: the same seed run in a 4-core Linux VM (gcc 11.4) produced the **identical fill count (3,961,523)** at 6.53M msgs/sec ([`results/benchmark.txt`](results/benchmark.txt)) — deterministic behavior across compilers and OSes. Reproduce with `bash scripts/run_benchmark_native.sh`.

### Simulation detail (Headline #2)

100 seeds × both strategies, **identical flow per seed pair**. If the two strategies saw different random flow, a PnL difference could be luck; feeding both the same seed's flow (a paired design) cancels the luck and isolates the strategy effect.

| strategy | mean PnL | PnL stdev | PnL variance | mean \|inv\| | max \|inv\| |
|----------|----------|-----------|--------------|--------------|-------------|
| symmetric (baseline) | 7,917 | 13,736 | 188.7M | 239.5 | 1,551 |
| Avellaneda–Stoikov | 5,502 | 2,016 | 4.1M | 26.2 | 345 |

**97.8% variance reduction.** The A–S strategy gives up some mean PnL (it sheds inventory instead of letting winners ride a drift) but cuts run-to-run stdev ~6.8× by keeping inventory near zero — same edge mechanism, a fraction of the risk. Raw data: [`results/results.csv`](results/results.csv); plots: [`python/analysis.ipynb`](python/analysis.ipynb).

The A–S quote center is the reservation price `mid − q·γ·σ²·(T−t)` (γ = 1e-4, σ = 0.75 ticks/event, T−t in remaining events); both strategies quote the same ±2-tick half-spread around their center. Flow: Poisson arrivals, random-walk mid, ~60/30/10 add/cancel/market mix, geometric sizes.

## Architecture

```
                 ┌──────────────────────── C++20 (hot path) ────────────────────────┐
 messages ──────▶│ engine.hpp   add_limit / add_market / cancel                     │──▶ events
                 │   │  price-time priority matching, event callbacks (templated)   │    (ack/fill/
                 │   ├─ book.hpp    vector<Level> indexed by tick + best cursors    │     cancel/
                 │   ├─ level.hpp   intrusive doubly-linked FIFO per price          │     reject)
                 │   ├─ pool.hpp    pre-allocated Order slots, O(1) alloc/free      │
                 │   ├─ flat_map.hpp open-addressing id → node map, O(1) cancel     │
                 │   └─ order.hpp   POD Order with intrusive links                  │
                 └──────────────────────────────────────────────────────────────────┘
                        ▲                          ▲
              cpp/bench/ (10M-msg harness)   python/bindings.cpp (pybind11)
                                                   ▲
                                       python/sim/ flow.py → strategies.py → run.py
                                                   → results/*.csv → analysis.ipynb
```

```
├── CMakeLists.txt              # C++20; targets: lob (header lib), tests, bench, pybind module
├── cpp/
│   ├── include/lob/            # the engine (header-only: templated event handler)
│   │   ├── order.hpp  level.hpp  book.hpp  engine.hpp  pool.hpp
│   │   ├── flat_map.hpp        # open-addressing id→node hash map
│   │   └── events.hpp          # Event struct + RecordingHandler (tests/bindings)
│   ├── tests/                  # scenario + unit + differential tests
│   │   └── reference_engine.hpp  # naive std::map matcher for differential testing
│   └── bench/bench_main.cpp    # throughput + p50/p99 harness
├── python/
│   ├── bindings.cpp            # pybind11 module (batch event draining)
│   ├── sim/flow.py             # Poisson arrivals + random-walk mid + order mix
│   ├── sim/strategies.py       # SymmetricMM, AvellanedaStoikovMM
│   ├── sim/run.py              # 100-seed paired experiment → CSV
│   ├── sim/test_bindings.py    # C++ scenarios replayed through Python
│   └── analysis.ipynb          # PnL distributions, inventory paths, variance bar
├── scripts/run_benchmark_native.sh  # one-command native benchmark + hardware capture
└── results/                    # benchmark_native.txt, benchmark.txt, results.csv, inventory_paths.csv
```

### Key design decisions

**Prices are integer ticks; no floats in the engine.** Exact comparison, no rounding drift, faster ops.

**`std::vector<Level>` indexed by tick, not `std::map`.** A map scatters nodes across the heap — every best-price lookup chases pointers and misses cache. A contiguous vector gives O(1) level access and prefetcher-friendly best-bid/ask scans, at the cost of bounding the price range up front (an easy trade).

**Intrusive FIFO per level.** `next`/`prev` live inside `Order` itself: one allocation, links travel with the data, and O(1) removal given the node pointer — which is exactly what makes cancel O(1) after the hash lookup.

**Object pool, no `new`/`delete` in the hot path.** All `Order` slots are pre-allocated; alloc/free are O(1) free-list pops with deterministic timing.

**Open-addressing hash map for id → node.** One contiguous probed array instead of `std::unordered_map`'s pointer-chasing buckets.

**Templated event callbacks.** The engine is decoupled from consumers with zero `std::function` indirection; the benchmark uses a counting handler, the bindings a recording handler drained in batches from Python.

**Debug/Release split.** Debug compiles a full-book invariant sweep into *every* operation (sorted levels, non-negative qty, cursor correctness, bid < ask, map/pool consistency). Release compiles the checks out. Never benchmark Debug; never trust correctness from Release alone.

## Build & run

Requires a C++20 compiler and CMake ≥ 3.16. For the Python parts: `pip install pybind11` (sim), `pip install pandas matplotlib notebook` (analysis only).

```bash
# Release build: engine + tests + bench + Python module
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j

# Debug build (invariant checks on) — correctness gate
cmake -S . -B build-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug -j
```

### Test

```bash
./build-debug/lob_tests          # or: ctest --test-dir build-debug
```

Runs unit tests (pool, level, book, hash map), the README scenario tests (multi-level sweeps, partial-fill cancels, thin/empty-book markets, time priority after cancels, crossing limits, duplicate ids, pool exhaustion), and a **differential test**: 5 seeds × 20k random messages through both the fast engine and a naive `std::map` reference matcher, requiring byte-identical event streams. All with per-op invariants enabled.

Tests use a bundled zero-dependency micro-framework by default (offline-friendly); configure with `-DLOB_USE_CATCH2=ON` to fetch and use real Catch2 v3 instead — the test sources are identical.

```bash
python3 python/sim/test_bindings.py   # binding cross-check: same scenarios via Python
```

### Benchmark

```bash
./build/lob_bench                # 10M messages, seed 42
./build/lob_bench 20000000 7 8   # [n_messages] [seed] [sample_every]
```

### Simulation experiment

```bash
python3 python/sim/run.py --seeds 100          # ~3 min; writes results/*.csv
python3 python/sim/run.py --summary-only       # re-print headline from CSV
python3 python/sim/run.py --seeds 5 --sigma 0  # sanity: zero vol ⇒ ~zero PnL & inventory
jupyter notebook python/analysis.ipynb         # plots
```

`run.py` supports `--seed-start N --append` to split long runs into chunks; the summary always aggregates the whole CSV.

## Reproducibility

Fixed seeds everywhere: the benchmark stream, each simulation seed's flow, and the paired replay are all deterministic — the same seed produces identical output across runs. The headline numbers above were produced with the defaults (`lob_bench 10000000 42 8`; `run.py --seeds 100 --events 4000 --sigma 0.75 --gamma 1e-4 --half-spread 2`).

## Non-goals & scaling discussion

No networking, no real exchange feeds, no persistence, no GUI. **The engine is single-threaded by design** — one instrument's book is inherently a serial data structure (matching order N+1 depends on the state after order N).

How it would scale: shard by instrument (one engine per symbol, symbols hash-partitioned across cores — this is how real exchanges scale, since books are independent), feed each shard through a single-producer/single-consumer lock-free ring buffer, pin threads to cores, and fan events out asynchronously. Cross-thread synchronization *inside* one book would add latency for zero throughput on a serial workload — knowing not to build that is the point of stating it here.
