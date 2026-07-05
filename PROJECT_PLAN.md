# Project Plan & Concept Guide — Limit Order Book Simulator

This document is the companion to `ReadMELimitOrderBook.md`. The README says *what* to build. This says **how**, **why**, and **what every concept means** — written so you can hand it to a recruiter as evidence you understand the system, and use it as your own build map.

Two audiences, one doc:
- **Concepts** are explained at reference level (concise definitions, focus on *why the design choice*).
- **C++ nuances** are explained more fully, since you know CS principles but are still learning the language. Wherever the design leans on a C++-specific behavior (memory layout, intrusive containers, ownership), there's a short "**C++ note**" box.

---

## 1. What you are actually building

You're building three things that stack on top of each other:

1. **A matching engine** (C++). The core data structure of every exchange. It holds resting orders and decides, when a new order arrives, *who trades with whom, in what order, at what price*. This is a pure algorithms-and-data-structures problem with hard latency requirements.

2. **A benchmark harness** (C++). Feeds the engine ~10M+ synthetic messages and measures how fast it goes (throughput) and how consistent each operation is (p50/p99 latency). This produces **Headline Number #1**.

3. **A market-making simulator** (Python driving the C++ engine via bindings). Simulates a market, runs two quoting strategies through identical order flow, and measures which one has *less volatile profit*. This produces **Headline Number #2**.

**Why recruiters care about exactly these two numbers.** Quant/HFT firms hire for two distinct skills, and this project demonstrates both:
- Throughput + latency = *you can write fast, correct systems code* (the engineering skill).
- PnL variance reduction = *you understand that a trading strategy is judged by risk-adjusted return, not just average profit* (the quant skill). A strategy that makes the same money with less variance is strictly better — that's the whole game.

---

## 2. Mental model: what a limit order book *is*

An **order book** is a running list of everyone's intentions to buy and sell one instrument (say, one stock).

- A **limit order** says "I'll buy up to 100 shares, but pay no more than $50.00" (a bid) or "I'll sell up to 100 shares, but accept no less than $50.02" (an ask/offer). If it can't trade immediately, it **rests** in the book waiting.
- The **bid side** is all resting buy orders, sorted best (highest) price first. The **ask side** is all resting sell orders, sorted best (lowest) price first.
- The **best bid** and **best ask** are the top of each side. The gap between them is the **spread**. The midpoint is the **mid price**.
- A **market order** says "buy/sell N shares right now at whatever price" — it doesn't rest, it immediately consumes resting orders on the opposite side until filled.
- A **cancel** removes a resting order you previously placed.

### Price–time priority (the matching rule)

When an incoming order can trade, the engine must decide *which* resting order it trades against. The universal rule is **price–time priority**:

1. **Price first:** better-priced resting orders trade first. A buyer sweeping the ask side hits the lowest ask before higher asks.
2. **Time second:** among orders at the *same* price, the one that arrived *earliest* trades first (FIFO — first in, first out).

This is the single invariant your engine exists to enforce correctly. Everything in the data-structure design (Section 4) is chosen to make "find best price" and "find oldest order at this price" both fast.

> **Worked example.** Book has asks: 3 orders resting at $50.02 (placed at times t1 < t2 < t3, sizes 100/100/100) and 1 order at $50.03 (size 100). A market buy for 250 shares arrives. Price priority sends it to $50.02 first. Time priority fills t1's 100, then t2's 100, then 50 of t3's 100 (t3 now has 50 left resting). The order never touches $50.03 because it filled at the better price first. That exact behavior is one of your correctness tests.

---

## 3. Concept glossary

### 3a. Market / quant concepts (reference level)

**Tick.** The smallest allowed price increment (e.g., $0.01). Prices are stored as *integer counts of ticks* ($50.02 → 5002) so the engine never touches floating point. Floats are avoided because rounding error breaks exact price comparison and equality, and float ops are slower and less predictable than integer ops.

**Aggressive vs. passive.** An order is *aggressive* (a.k.a. marketable) if it trades immediately on arrival — a market order, or a limit order priced through the opposite side (a buy limit at or above the best ask). It's *passive* if it rests. A crossing limit order is handled as aggressive for the marketable portion, and any remainder rests passively.

**Fill.** A trade event: quantity X of an incoming order matched quantity X of a resting order at the resting order's price. One incoming order can produce many fills (sweeping levels).

**Market making.** Continuously posting *both* a bid and an ask, aiming to earn the spread — buy at your bid, sell at your ask, pocket the difference — while managing the risk that the price moves against your accumulated position.

**Inventory.** The net position a market maker is holding (long if you've bought more than sold, short if the reverse). Inventory is *risk*: if you're long 500 shares and the price drops, you lose. The core tension of market making is: quote tight to earn spread, but don't let inventory drift so far that a price move wipes out your spread earnings.

**Symmetric quoting (baseline strategy).** Always quote your bid and ask an equal distance below/above the mid, ignoring your inventory. Simple, but it lets inventory drift — it keeps buying even when you're already dangerously long.

**Inventory-aware skewing (Avellaneda–Stoikov, simplified).** Adjust your quotes based on how much inventory you hold. If you're long (too many shares), lower *both* quotes: this makes your ask more attractive (you sell faster, shedding inventory) and your bid less attractive (you buy slower). The quotes "skew" to push your inventory back toward zero. The classic Avellaneda–Stoikov model derives this skew from a "reservation price" = mid − (inventory × risk_aversion × volatility² × time_left). You'll implement a simplified version: **reservation_price = mid − q·γ·σ²·(T−t)**, then quote symmetrically around the *reservation* price instead of the mid. The whole point: same average profit, **less variance**, because you're not accumulating unbounded inventory risk.

**PnL (profit and loss).** Realized cash from trades plus the mark-to-market value of current inventory. Measured per simulation run.

**Why variance, not just mean PnL?** Two strategies can have the same average PnL, but one swings wildly (some runs great, some catastrophic) and one is steady. In trading, the steady one is worth far more — you can lever it up, it won't blow up, investors trust it. Reducing PnL variance while holding mean roughly constant is the demonstrable "edge" of the smart strategy. Your headline stat is the **% reduction in PnL variance**, measured across 100 random seeds run through *identical* order flow for both strategies (paired comparison — see Section 6).

**Poisson arrivals.** A standard model for "events happening randomly at some average rate." Orders don't arrive on a clock; they arrive at random moments. A Poisson process with intensity λ means the *time between* arrivals is exponentially distributed with mean 1/λ. You use it to generate realistic, random-but-controllable order flow. The mid price is modeled as a **random walk** (each step, nudge it up or down randomly) so the strategies face genuine price risk.

**p50 / p99 latency.** Percentiles of per-operation timing. p50 (median) = typical speed. p99 = the slow tail — 1% of ops are at least this slow. p99 matters more than the average in trading: a rare 100µs stall can mean a missed trade or a bad fill. Reporting p99 (not just the mean) signals you understand tail latency, which is the thing HFT engineers obsess over.

**Sustained throughput.** Messages processed per second *over a long run* (≥10M messages), not a burst. "Sustained" is the honest number because it includes cache effects, allocation pressure, and the real message mix — a short burst can look artificially fast.

### 3b. Systems / C++ concepts

**Matching engine hot path.** The "hot path" is the code that runs on *every single message* — add, cancel, match. Millions of times per second. Optimization effort concentrates here; anything outside it (setup, logging, reporting) barely matters. The whole design brief is "do zero avoidable work in the hot path."

**Cache-friendliness / data locality.** RAM is slow; the CPU cache is ~100× faster. Accessing memory that's contiguous and predictable lets the CPU prefetch and stay in cache. Accessing scattered pointers (a linked structure spread across the heap) causes cache misses that dominate runtime. Nearly every data-structure choice in this project is "the contiguous, predictable option beats the theoretically-elegant pointer-chasing option."

> **C++ note — why `std::vector` of levels, not `std::map`.** The "obvious" way to store price levels is a `std::map<price, Level>` (a balanced tree), giving sorted order and O(log n) lookup. This project deliberately rejects it. A `std::map` scatters its nodes across the heap → every best-bid lookup chases pointers → cache misses. Instead, prices live in a **contiguous `std::vector<Level>` indexed by tick** over a bounded price range. Level access becomes O(1) array indexing, the memory is one cache-friendly block, and scanning for the best bid/ask is a fast linear walk that the prefetcher loves. Tradeoff: you must bound the price range up front and you "waste" memory on empty levels — an acceptable trade for the speed, and a design decision worth explaining in an interview.

**Intrusive linked list.** In a *normal* (`std::list`) linked list, the list owns separate node objects that each *point to* your data — two allocations, two cache misses per element. In an **intrusive** list, the `next`/`prev` pointers live *inside the `Order` struct itself*. The order *is* the node. One allocation, the links travel with the data. This is why `level.hpp` says "intrusive doubly-linked FIFO of orders."

> **C++ note.** Intrusive lists trade a little encapsulation (the `Order` struct carries list bookkeeping it "shouldn't" know about) for big wins: fewer allocations, better locality, and O(1) removal *given a pointer to the node* — you don't have to search the list to erase. That last property is what makes cancels O(1).

**Object pool allocator.** Calling `new`/`delete` (heap allocation) in the hot path is fatal for latency: the allocator takes a lock, searches free lists, and hands back memory scattered across the heap — unpredictable, slow, and cache-hostile. An **object pool** pre-allocates a big fixed-size array of `Order` slots once at startup. "Allocating" an order = pop a free slot (O(1), no syscall). "Freeing" = push it back on the free list. No `new`/`delete` in the hot path, contiguous memory, deterministic timing. This is `pool.hpp`.

> **C++ note — RAII vs. the hot path.** Idiomatic C++ leans on RAII (constructors acquire, destructors release) and smart pointers (`std::unique_ptr`) so memory frees itself. That's great for correctness but each `make_unique` is a heap allocation. In hot-path systems code you deliberately step *back* from that: raw indices/pointers into a pool you own, with lifetime managed by the pool, not by RAII. Understanding *when to break the idiom* is exactly the kind of judgment this project demonstrates.

**Open-addressing hash map (order-ID → node).** To cancel order #12345 in O(1), you need to jump straight from its ID to its node in the book. That's a hash map `order_id → Order*`. "Open addressing" means collisions are resolved by probing the next slot in one contiguous array (vs. "chaining," which hangs a linked list off each bucket and scatters memory). Open addressing keeps everything in one cache-friendly array — same locality theme again. (`std::unordered_map` uses chaining and is comparatively slow; a flat/open-addressed map is the fast choice.)

**Event callbacks.** The engine doesn't *know* who consumes fills. It just calls a function you registered (`on_fill`, `on_ack`, `on_cancel`) whenever an event happens. This decouples the engine (pure, fast, testable) from consumers (the benchmark counter, the Python simulator). In C++ this is typically a template callback or `std::function`; template callbacks avoid the indirect-call overhead of `std::function` in the hot path.

**pybind11.** A library that wraps C++ classes so Python can call them as if they were Python objects. Your simulator is written in Python (fast to iterate, great plotting) but the *engine* stays in C++ (fast to run). `bindings.cpp` is the glue: it exposes `Engine.add_order(...)`, etc., to Python. The Python sim generates flow and strategy decisions; the C++ engine does the matching.

> **C++ note — why split the language at all.** You *could* write the sim in C++ too, but you'd iterate 10× slower and fight to make plots. And you *could* write the engine in Python, but it'd be ~100× too slow to benchmark honestly. The split — C++ for the hot inner loop, Python for orchestration and analysis — is the standard quant-dev pattern, and knowing where to draw that line is itself a signal.

**CMake, `-O3 -march=native`.** CMake is the build-system generator (it produces the actual `make`/`ninja` build). `-O3` = maximum compiler optimization. `-march=native` = "compile for *this exact CPU*," letting the compiler use the newest instructions your machine has. Both are why your benchmark number is defensible — but you must **record the flags and hardware** with the result, because `-march=native` numbers aren't portable.

---

## 4. Architecture walkthrough (file by file)

The layout from the README, annotated with what each file *does* and the concept it embodies.

```
cpp/include/lob/
  order.hpp    Order struct: id, side, price(ticks), qty, timestamps, + intrusive next/prev
  level.hpp    One price level: head/tail pointers of the FIFO order list + total qty
  book.hpp     The book: vector<Level> indexed by tick, best-bid/best-ask cursors
  engine.hpp   The brain: add / cancel / market, runs matching, emits events
  pool.hpp     Object pool: pre-allocated Order slots, O(1) alloc/free
```

**`order.hpp` — the atom.** A plain struct: `id`, `side` (buy/sell), `price` (int ticks), `qty` (int), a timestamp, and the intrusive `next`/`prev` links. Keep it small and trivially copyable — every byte here is touched millions of times, so struct size directly affects cache behavior. *(C++ note: prefer fixed-width types like `int32_t`/`uint64_t` here so the layout is explicit and portable.)*

**`level.hpp` — one price.** Holds the head and tail of that price's intrusive FIFO list and a running `total_qty`. Adding an order = append at tail (newest, lowest time priority). Matching = consume from head (oldest, highest time priority). O(1) both ends.

**`book.hpp` — all prices.** A `std::vector<Level>` where index = tick. Plus two cursors tracking the current best bid tick and best ask tick so you don't rescan from the array edge each time — you nudge the cursor outward when a level empties, inward when a better order arrives. *This is where the "vector not map" decision lives.*

**`engine.hpp` — the rules.** The public API: `add_limit`, `add_market`, `cancel`. On an incoming order it (1) checks if it's marketable against the best opposite level, (2) if so, walks levels by price and orders by time, producing fills until filled or no longer marketable, (3) rests any remainder. It updates the pool, the ID→node map, and the best-bid/ask cursors, and fires event callbacks. This file is the correctness-critical core — most of your tests target it.

**`pool.hpp` — the memory.** Pre-allocated `Order` storage + a free list. `allocate()`/`deallocate()` are O(1) and heap-free. Owns object lifetime so the rest of the code uses cheap indices/pointers.

```
python/
  bindings.cpp     pybind11: expose Engine to Python
  sim/flow.py      Poisson arrivals + random-walk mid + order-mix generator
  sim/strategies.py SymmetricMM (baseline) + AvellanedaStoikovMM (skewed)
  sim/run.py       Run 100 seeds × 2 strategies on identical flow → CSV
  analysis.ipynb   Plots: PnL distributions, inventory paths, variance comparison
```

---

## 5. Build plan — phase by phase

The README's 4 milestones, expanded into concrete steps with the concept you're exercising and the "done" bar for each. **Correctness before speed before strategy** — never optimize or simulate on top of an engine you haven't proven correct.

### Phase 0 — Toolchain & skeleton (before Week 1)
- Install a C++20 compiler (clang or gcc), CMake, and a test framework (Catch2 or GoogleTest — Catch2 is lighter to set up).
- Create the folder skeleton and a `CMakeLists.txt` with four targets: the engine library, tests, bench, and (later) the pybind module. Set `-O3 -march=native` for release, and a **debug build with invariant checks on**.
- **Done when:** an empty test compiles and runs via `ctest`.

> **C++ note.** Set up two build configs from day one: a **debug** build (assertions and invariant checks compiled in, no aggressive optimization — this is where you catch bugs) and a **release** build (`-O3 -march=native`, checks compiled out — this is where you benchmark). The invariant checks from the README's test list live behind a macro so they vanish in release. Never benchmark a debug build; never trust correctness from a release build alone.

### Phase 1 — Engine + tests green (Week 1)
Build in this order so each piece is testable before the next depends on it:
1. `Order` struct and the object `pool` (test: allocate N, free, re-allocate reuses slots).
2. `Level` intrusive FIFO (test: append preserves order, pop from head is oldest).
3. `Book` vector-of-levels + best-bid/ask cursors (test: cursor tracks correctly as levels fill/empty).
4. `Engine`: `add_limit` → resting; then matching for market and crossing limits; then `cancel` via the ID→node map.

Then write **every correctness test from the README** and make them pass:
- Partial fill sweeping multiple levels
- Cancel of a partially-filled order
- Market order into an empty/thin book (must not crash or over-fill)
- Time priority preserved within a level after cancels
- Crossing limit acts aggressive, remainder rests
- Debug-build invariants after every op: levels sorted, qty ≥ 0, bid < ask

- **Done when:** the whole test suite is green in the debug build with invariants on. **Do not proceed to benchmarking until this holds.**

### Phase 2 — Benchmark, profile, optimize (Week 2) → **Headline #1**
1. Write a **message generator** producing the README's mix: ~60% adds / 30% cancels / 10% aggressive. Use a fixed seed so runs are reproducible.
2. Feed ≥10M messages through the engine under Google Benchmark. Measure **sustained msgs/sec** and record **p50/p99 latency per op type** (bucket timings per op, sort, take percentiles).
3. Profile with `perf` (Linux) to find the hot spots. Typical wins: shrink `Order`, kill an accidental allocation, fix a cache-unfriendly access, replace `std::unordered_map` with an open-addressed map.
4. Lock the number into a results table **with hardware, compiler flags, and message mix recorded**. Target: single-digit millions msgs/sec sustained on a laptop.

> **C++ note — measuring latency honestly.** Time with `std::chrono::steady_clock` or `rdtsc`, but beware: the measurement itself can cost more than the op. Time *batches* and/or use Google Benchmark's machinery, and make sure `-O3` didn't optimize your loop away (consume the result with `benchmark::DoNotOptimize`). A p99 that's wildly above p50 usually points at an allocation or a cache miss — that's your profiling lead.

### Phase 3 — Bindings + simulator + strategies (Week 3) → **Headline #2**
1. `bindings.cpp`: expose the engine to Python with pybind11. Sanity-test: place orders from Python, confirm fills match the C++ tests.
2. `flow.py`: Poisson arrivals, random-walk mid, parameterized spread and order-size distribution.
3. `strategies.py`:
   - `SymmetricMM`: quote mid ± half-spread, ignore inventory (baseline).
   - `AvellanedaStoikovMM`: compute reservation price = mid − q·γ·σ²·(T−t), quote around *that*. Same spread, inventory-skewed center.
4. `run.py`: for each of 100 seeds, generate **one** flow and run **both** strategies through that *same* flow (paired). Record per run: total PnL, mean/max |inventory|, max drawdown. Aggregate PnL variance across seeds per strategy.
5. Compute the headline: **% reduction in PnL variance**, A–S vs. symmetric.

> **Why identical flow per seed pair.** If the two strategies saw *different* random flow, you couldn't tell whether a PnL difference came from the strategy or from luck. Feeding both the *same* seed's flow (a paired/matched design) cancels the luck and isolates the strategy effect. This is the single most important methodology point in the sim, and worth one sentence in your README.

### Phase 4 — Analysis, plots, polish (Week 4)
- `analysis.ipynb`: PnL distribution histograms (the two strategies overlaid — you should visibly see A–S is narrower), inventory-over-time paths (symmetric drifts, A–S mean-reverts to zero), and the variance comparison bar.
- Final README: architecture diagram, the two headline numbers with methodology, hardware/flags table, and an explicit **non-goals / single-threaded** statement plus a paragraph on how you'd shard/multithread it (shows you know the next step without over-building).

---

## 6. How you'll know it's correct (verification strategy)

Correctness is layered, cheapest checks first:

1. **Unit tests** on each component (pool, level, book) in isolation.
2. **Scenario tests** on the engine — the README's list, each a hand-computed expected outcome.
3. **Invariants after every op** in debug builds (sorted levels, non-negative qty, bid < ask). These catch bugs your explicit tests didn't imagine.
4. **Cross-check the binding**: run the same scenarios through Python that you ran in C++; identical fills prove the binding didn't distort behavior.
5. **Sim sanity checks**: with zero volatility and symmetric flow, both strategies' inventory should hover near zero and PnL near zero — if not, the sim has a bug, not an edge.
6. **Reproducibility**: fixed seeds everywhere; the same seed must produce byte-identical output across runs.

A strong move for the benchmark specifically: keep a **slow reference matcher** (a naive `std::map`-based engine) and assert the fast engine produces identical fills on random message streams. If they ever diverge, the fast engine has a bug. This "fast impl vs. obvious impl" differential test is the gold standard for this kind of code.

---

## 7. Suggested first session

If you want a concrete starting point after this plan:
1. Phase 0 toolchain + `CMakeLists.txt` with debug/release configs.
2. `Order` + `pool.hpp` + their tests.
3. `level.hpp` + tests.

That gets you a compiling, tested foundation to build the engine on — and confidence the memory model works before any matching logic exists.

---

## Appendix — one-line glossary

| Term | One-liner |
|---|---|
| Limit order | Trade only at my price or better; rests if it can't. |
| Market order | Trade now at any price; never rests. |
| Price–time priority | Best price first; ties broken by earliest arrival. |
| Spread | Best ask − best bid. |
| Tick | Smallest price increment; prices stored as integer ticks. |
| Aggressive/marketable | Order that trades on arrival. |
| Fill | A single matched trade event. |
| Inventory | Net position held; the market maker's risk. |
| Reservation price | Inventory-adjusted mid used by A–S to skew quotes. |
| PnL variance | Run-to-run swing in profit; lower is better. |
| Poisson arrivals | Model for random-timed order flow at rate λ. |
| p50 / p99 | Median / 99th-percentile per-op latency. |
| Hot path | Code run on every message; where optimization matters. |
| Intrusive list | Linked-list pointers stored inside the data object. |
| Object pool | Pre-allocated slots; O(1) alloc/free, no heap in hot path. |
| Open addressing | Hash collisions probed in one contiguous array. |
| pybind11 | Library exposing C++ classes to Python. |
