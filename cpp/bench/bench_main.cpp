// bench_main.cpp — benchmark harness (Headline #1).
//
// Feeds >= 10M synthetic messages through the engine with the README's mix
// (~60% adds / 30% cancels / 10% aggressive) and reports:
//   * sustained throughput (msgs/sec over the whole run), and
//   * p50 / p99 / p99.9 latency per op type.
//
// Methodology notes (honesty matters more than the number):
//   * Messages are generated on the fly with a ~2ns xorshift RNG relative to
//     the current best bid/ask, because a realistic mix (is this order
//     marketable? which id is cancellable?) depends on live book state.
//     Generation cost is measured separately in a calibration pass and
//     reported so it can be discounted.
//   * Throughput pass runs untimed-per-op (one clock read total).
//     Latency pass re-runs the same stream timing every K-th op with
//     steady_clock to keep observer overhead off the throughput number.
//   * A volatile sink consumes engine results so -O3 cannot delete the work.
//   * Run the Release build only. Never benchmark Debug.
//
// Usage: lob_bench [n_messages] [seed] [sample_every]

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "lob/engine.hpp"

using namespace lob;
using Clock = std::chrono::steady_clock;

namespace {

// Counts events; cheap enough to be honest, present enough to be realistic.
struct CountingHandler {
    std::uint64_t acks = 0, fills = 0, cancels = 0, rejects = 0;
    std::int64_t traded_qty = 0;
    void on_ack(OrderId) { ++acks; }
    void on_fill(OrderId, OrderId, Price, Qty qty, Side) { ++fills; traded_qty += qty; }
    void on_cancel(OrderId, Qty) { ++cancels; }
    void on_reject(OrderId) { ++rejects; }
};

struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed) : s(seed ? seed : 0x9E3779B97F4A7C15ULL) {}
    inline std::uint64_t next() {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        return s;
    }
    inline std::uint64_t below(std::uint64_t n) { return next() % n; }
};

enum OpType : int { OpAdd = 0, OpCancel = 1, OpAggressive = 2, kNumOps = 3 };
const char* kOpNames[kNumOps] = {"add", "cancel", "aggressive"};

constexpr Price kMaxTick = 20000;
constexpr Price kMid = 10000;

// One message-driver step: decides the op from the mix, builds it relative to
// current book state, applies it. Returns the op type executed.
template <class Eng>
inline int step(Eng& eng, Rng& rng, std::vector<OrderId>& live, OrderId& next_id) {
    const std::uint64_t roll = rng.below(100);
    if (roll < 60 || live.empty()) {
        // Passive add near the current inside (or mid if that side is empty).
        const Side side = rng.below(2) == 0 ? Side::Buy : Side::Sell;
        const Price off = static_cast<Price>(rng.below(10));
        Price px;
        if (side == Side::Buy) {
            const Price base = eng.has_bid() ? eng.best_bid() : kMid;
            px = static_cast<Price>(std::max<Price>(1, base - off));
        } else {
            const Price base = eng.has_ask() ? eng.best_ask() : kMid;
            px = static_cast<Price>(std::min<Price>(kMaxTick, base + off));
        }
        const Qty qty = static_cast<Qty>(1 + rng.below(100));
        const OrderId id = next_id++;
        eng.add_limit(id, side, px, qty);
        live.push_back(id);
        return OpAdd;
    }
    if (roll < 90) {
        // Cancel a random previously-added id (some are already gone —
        // that reject path is part of a realistic feed too).
        const std::size_t k = rng.below(live.size());
        const OrderId id = live[k];
        live[k] = live.back();
        live.pop_back();
        eng.cancel(id);
        return OpCancel;
    }
    // Aggressive: marketable limit half the time, pure market otherwise.
    const Side side = rng.below(2) == 0 ? Side::Buy : Side::Sell;
    const Qty qty = static_cast<Qty>(1 + rng.below(300));
    const OrderId id = next_id++;
    if (rng.below(2) == 0) {
        eng.add_market(id, side, qty);
    } else {
        const Price px = side == Side::Buy
            ? (eng.has_ask() ? static_cast<Price>(std::min<Price>(kMaxTick, eng.best_ask() + 2)) : kMid)
            : (eng.has_bid() ? static_cast<Price>(std::max<Price>(1, eng.best_bid() - 2)) : kMid);
        eng.add_limit(id, side, px, qty);
        // Remainder may rest; make it cancellable like any other add.
        live.push_back(id);
    }
    return OpAggressive;
}

double percentile(std::vector<double>& v, double p) {
    if (v.empty()) return 0.0;
    const std::size_t k = static_cast<std::size_t>(p * static_cast<double>(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

} // namespace

int main(int argc, char** argv) {
    const std::uint64_t n_messages = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 10'000'000ULL;
    const std::uint64_t seed = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 42ULL;
    const std::uint64_t sample_every = argc > 3 ? std::strtoull(argv[3], nullptr, 10) : 8ULL;

#if defined(LOB_ENABLE_INVARIANTS)
    std::fprintf(stderr, "WARNING: invariants are compiled in — this is a Debug "
                         "build. Do not trust these numbers.\n");
#endif

    // ---- calibration: RNG/driver overhead without the engine ---------------
    {
        Rng rng(seed);
        volatile std::uint64_t sink = 0;
        const auto t0 = Clock::now();
        for (std::uint64_t i = 0; i < 10'000'000ULL; ++i) sink += rng.next();
        const auto t1 = Clock::now();
        const double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() / 10e6;
        std::printf("calibration: raw RNG cost ~%.2f ns/draw\n", ns);
    }

    // ---- pass 1: sustained throughput (one clock read pair) ----------------
    std::uint64_t op_counts[kNumOps] = {0, 0, 0};
    double elapsed_s = 0.0;
    std::uint64_t total_fills = 0;
    {
        Engine<CountingHandler> eng(kMaxTick, 1 << 22);
        Rng rng(seed);
        std::vector<OrderId> live;
        live.reserve(1 << 22);
        OrderId next_id = 1;

        const auto t0 = Clock::now();
        for (std::uint64_t i = 0; i < n_messages; ++i)
            ++op_counts[step(eng, rng, live, next_id)];
        const auto t1 = Clock::now();

        elapsed_s = std::chrono::duration<double>(t1 - t0).count();
        total_fills = eng.handler().fills;
        // Consume state so the optimizer cannot discard the run.
        volatile std::int64_t sink = eng.handler().traded_qty + eng.best_bid() + eng.best_ask();
        (void)sink;
    }

    // ---- pass 2: per-op latency, sampled ------------------------------------
    std::vector<double> lat[kNumOps];
    {
        Engine<CountingHandler> eng(kMaxTick, 1 << 22);
        Rng rng(seed);
        std::vector<OrderId> live;
        live.reserve(1 << 22);
        OrderId next_id = 1;
        for (auto& v : lat) v.reserve(n_messages / (sample_every * 2) + 16);

        for (std::uint64_t i = 0; i < n_messages; ++i) {
            if (i % sample_every == 0) {
                const auto t0 = Clock::now();
                const int op = step(eng, rng, live, next_id);
                const auto t1 = Clock::now();
                lat[op].push_back(std::chrono::duration<double, std::nano>(t1 - t0).count());
            } else {
                step(eng, rng, live, next_id);
            }
        }
        volatile std::int64_t sink = eng.handler().traded_qty;
        (void)sink;
    }

    // ---- report -------------------------------------------------------------
    const double msgs_per_sec = static_cast<double>(n_messages) / elapsed_s;
    std::printf("\n=== LOB benchmark ===\n");
    std::printf("messages          : %llu\n", static_cast<unsigned long long>(n_messages));
    std::printf("mix (actual)      : %.1f%% adds / %.1f%% cancels / %.1f%% aggressive\n",
                100.0 * static_cast<double>(op_counts[OpAdd]) / static_cast<double>(n_messages),
                100.0 * static_cast<double>(op_counts[OpCancel]) / static_cast<double>(n_messages),
                100.0 * static_cast<double>(op_counts[OpAggressive]) / static_cast<double>(n_messages));
    std::printf("fills emitted     : %llu\n", static_cast<unsigned long long>(total_fills));
    std::printf("elapsed           : %.3f s\n", elapsed_s);
    std::printf("sustained         : %.2f M msgs/sec\n", msgs_per_sec / 1e6);
    std::printf("\nper-op latency (sampled every %llu ops; includes ~small driver overhead)\n",
                static_cast<unsigned long long>(sample_every));
    std::printf("%-12s %10s %10s %10s %10s\n", "op", "n", "p50(ns)", "p99(ns)", "p99.9(ns)");
    for (int op = 0; op < kNumOps; ++op) {
        std::vector<double>& v = lat[op];
        const double p50 = percentile(v, 0.50);
        const double p99 = percentile(v, 0.99);
        const double p999 = percentile(v, 0.999);
        std::printf("%-12s %10zu %10.0f %10.0f %10.0f\n", kOpNames[op], v.size(), p50, p99, p999);
    }
    std::printf("\nseed=%llu  (fixed seed => reproducible stream)\n",
                static_cast<unsigned long long>(seed));
    return 0;
}
