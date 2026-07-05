"""run.py — the paired 100-seed experiment (Headline #2).

For each seed, ONE background flow is generated and BOTH strategies are run
through that identical flow (paired/matched design: identical randomness for
both arms cancels luck and isolates the strategy effect). Per run we record
total PnL, mean/max |inventory|, and max drawdown; across seeds we compare
PnL variance and report the headline:

    % reduction in PnL variance, Avellaneda-Stoikov vs. symmetric.

Usage:
    python3 run.py [--seeds 100] [--events 4000] [--out ../../results]

Requires the compiled C++ engine module (lob_engine). The script looks for it
next to this file, on PYTHONPATH, and in ../../build*.
"""

from __future__ import annotations

import argparse
import csv
import glob
import os
import statistics
import sys

# --- locate the compiled lob_engine module -----------------------------------
_HERE = os.path.dirname(os.path.abspath(__file__))
for pattern in ("build", "build-*"):
    for d in glob.glob(os.path.join(_HERE, "..", "..", pattern)):
        if glob.glob(os.path.join(d, "lob_engine*")):
            sys.path.insert(0, os.path.abspath(d))
sys.path.insert(0, _HERE)

import lob_engine as lob  # noqa: E402

from flow import ADD, BUY, CANCEL, MARKET, SELL, Flow, FlowConfig, generate  # noqa: E402
from strategies import AvellanedaStoikovMM, SymmetricMM  # noqa: E402

MAX_TICK = 20000
POOL_CAPACITY = 1 << 16
MM_SIZE = 5           # quote size per side
REQUOTE_EVERY = 1     # re-evaluate quotes on every background event


class RunResult:
    def __init__(self, seed, strategy, pnl, mean_abs_inv, max_abs_inv, max_drawdown,
                 n_fills, inventory_path):
        self.seed = seed
        self.strategy = strategy
        self.pnl = pnl
        self.mean_abs_inv = mean_abs_inv
        self.max_abs_inv = max_abs_inv
        self.max_drawdown = max_drawdown
        self.n_fills = n_fills
        self.inventory_path = inventory_path


def run_strategy(flow: Flow, strategy) -> RunResult:
    """Replay one pre-generated flow against one strategy."""
    eng = lob.Engine(max_tick=MAX_TICK, pool_capacity=POOL_CAPACITY)

    next_id = 1

    def new_id():
        nonlocal next_id
        i = next_id
        next_id += 1
        return i

    # Background book state: id -> remaining qty (kept in arrival order for
    # deterministic cancel targeting via the flow's uniform draw).
    bg_live: dict[int, int] = {}
    mm_ids: set[int] = set()
    mm_bid_id = mm_ask_id = None
    last_quote = None

    cash = 0.0
    inventory = 0
    equity_peak = -float("inf")
    max_drawdown = 0.0
    inv_abs_sum = 0
    max_abs_inv = 0
    n_fills = 0
    inventory_path = []

    n_events = len(flow.events)

    def consume_events():
        nonlocal cash, inventory, n_fills
        for ev_type, oid, other, price, qty, side in eng.drain_events():
            if ev_type != lob.EV_FILL:
                if ev_type == lob.EV_CANCEL and other == 0 and oid in bg_live:
                    bg_live.pop(oid, None)
                continue
            # Maker (resting) side of the fill.
            if other in mm_ids:
                if side == BUY:   # taker bought => MM (maker) sold
                    inventory -= qty
                    cash += price * qty
                else:             # taker sold => MM bought
                    inventory += qty
                    cash -= price * qty
                n_fills += 1
            elif other in bg_live:
                bg_live[other] -= qty
                if bg_live[other] <= 0:
                    del bg_live[other]
            # Taker side of the fill (MM quote crossed a stale book).
            if oid in mm_ids:
                if side == BUY:
                    inventory += qty
                    cash -= price * qty
                else:
                    inventory -= qty
                    cash += price * qty
                n_fills += 1
            elif oid in bg_live:
                # A background add crossed on arrival: only its unmatched
                # remainder actually rests.
                bg_live[oid] -= qty
                if bg_live[oid] <= 0:
                    del bg_live[oid]

    for step, ev in enumerate(flow.events):
        # --- market maker requotes (cancel/replace only when quotes move) ---
        if step % REQUOTE_EVERY == 0:
            time_left = float(n_events - step)
            q = strategy.quotes(ev.mid, inventory, time_left)
            bid = max(1, min(MAX_TICK, q.bid))
            ask = max(1, min(MAX_TICK, q.ask))
            if last_quote != (bid, ask):
                if mm_bid_id is not None:
                    eng.cancel(mm_bid_id)   # reject if already filled: fine
                if mm_ask_id is not None:
                    eng.cancel(mm_ask_id)
                mm_bid_id = new_id()
                mm_ids.add(mm_bid_id)
                eng.add_limit(mm_bid_id, BUY, bid, MM_SIZE)
                mm_ask_id = new_id()
                mm_ids.add(mm_ask_id)
                eng.add_limit(mm_ask_id, SELL, ask, MM_SIZE)
                last_quote = (bid, ask)
                consume_events()

        # --- background flow --------------------------------------------------
        if ev.kind == ADD:
            oid = new_id()
            price = ev.mid - ev.offset if ev.side == BUY else ev.mid + ev.offset
            price = max(1, min(MAX_TICK, price))
            eng.add_limit(oid, ev.side, price, ev.size)
            bg_live[oid] = ev.size
        elif ev.kind == CANCEL:
            if bg_live:
                keys = list(bg_live.keys())
                target = keys[int(ev.u * len(keys)) % len(keys)]
                eng.cancel(target)
                bg_live.pop(target, None)
        else:  # MARKET
            eng.add_market(new_id(), ev.side, ev.size)

        consume_events()

        # --- accounting -------------------------------------------------------
        equity = cash + inventory * ev.mid
        equity_peak = max(equity_peak, equity)
        max_drawdown = max(max_drawdown, equity_peak - equity)
        inv_abs_sum += abs(inventory)
        max_abs_inv = max(max_abs_inv, abs(inventory))
        inventory_path.append(inventory)

    pnl = cash + inventory * flow.final_mid   # realized + mark-to-market
    return RunResult(
        seed=flow.seed,
        strategy=strategy.name,
        pnl=pnl,
        mean_abs_inv=inv_abs_sum / n_events,
        max_abs_inv=max_abs_inv,
        max_drawdown=max_drawdown,
        n_fills=n_fills,
        inventory_path=inventory_path,
    )


def main() -> None:
    ap = argparse.ArgumentParser(description="Paired MM strategy experiment")
    ap.add_argument("--seeds", type=int, default=100)
    ap.add_argument("--seed-start", type=int, default=1,
                    help="first seed (use with --append to run in chunks)")
    ap.add_argument("--append", action="store_true",
                    help="append to existing results.csv instead of overwriting")
    ap.add_argument("--summary-only", action="store_true",
                    help="just re-print the summary from an existing results.csv")
    ap.add_argument("--events", type=int, default=4000)
    ap.add_argument("--sigma", type=float, default=0.75)
    ap.add_argument("--gamma", type=float, default=1e-4)
    ap.add_argument("--half-spread", type=int, default=2)
    ap.add_argument("--out", default=os.path.join(_HERE, "..", "..", "results"))
    ap.add_argument("--save-paths", type=int, default=8,
                    help="save inventory paths for the first N seeds")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    results_csv = os.path.join(args.out, "results.csv")
    paths_csv = os.path.join(args.out, "inventory_paths.csv")

    if not args.summary_only:
        cfg = FlowConfig(n_events=args.events, sigma=args.sigma)
        strategies = [
            SymmetricMM(half_spread=args.half_spread),
            AvellanedaStoikovMM(half_spread=args.half_spread, gamma=args.gamma,
                                sigma=args.sigma),
        ]

        results: list[RunResult] = []
        paths_rows = []
        for seed in range(args.seed_start, args.seeds + 1):
            flow = generate(seed, cfg)          # ONE flow ...
            for strat in strategies:            # ... BOTH strategies (paired)
                r = run_strategy(flow, strat)
                results.append(r)
                if seed <= args.save_paths:
                    for step, inv in enumerate(r.inventory_path):
                        paths_rows.append((seed, r.strategy, step, inv))
            if seed % 20 == 0:
                print(f"  ... seed {seed} done")

        # ---- write CSVs ------------------------------------------------------
        fresh = not (args.append and os.path.exists(results_csv))
        with open(results_csv, "w" if fresh else "a", newline="") as f:
            w = csv.writer(f)
            if fresh:
                w.writerow(["seed", "strategy", "pnl", "mean_abs_inventory",
                            "max_abs_inventory", "max_drawdown", "mm_fills"])
            for r in results:
                w.writerow([r.seed, r.strategy, f"{r.pnl:.2f}",
                            f"{r.mean_abs_inv:.3f}", r.max_abs_inv,
                            f"{r.max_drawdown:.2f}", r.n_fills])

        fresh_paths = not (args.append and os.path.exists(paths_csv))
        with open(paths_csv, "w" if fresh_paths else "a", newline="") as f:
            w = csv.writer(f)
            if fresh_paths:
                w.writerow(["seed", "strategy", "step", "inventory"])
            w.writerows(paths_rows)
        print(f"wrote {results_csv}")

    # ---- summary (from the CSV, so chunked runs aggregate correctly) --------
    by_strategy: dict[str, dict[str, list[float]]] = {}
    with open(results_csv, newline="") as f:
        for row in csv.DictReader(f):
            s = by_strategy.setdefault(row["strategy"],
                                       {"pnl": [], "mean_abs_inv": [], "max_abs_inv": []})
            s["pnl"].append(float(row["pnl"]))
            s["mean_abs_inv"].append(float(row["mean_abs_inventory"]))
            s["max_abs_inv"].append(float(row["max_abs_inventory"]))

    n_runs = len(next(iter(by_strategy.values()))["pnl"])
    print(f"\n{'strategy':<22}{'mean PnL':>12}{'PnL stdev':>12}{'PnL var':>16}"
          f"{'mean|inv|':>12}{'max|inv|':>10}")
    for name, s in by_strategy.items():
        print(f"{name:<22}{statistics.mean(s['pnl']):>12.1f}"
              f"{statistics.stdev(s['pnl']):>12.1f}"
              f"{statistics.variance(s['pnl']):>16.1f}"
              f"{statistics.mean(s['mean_abs_inv']):>12.2f}"
              f"{max(s['max_abs_inv']):>10.0f}")

    v_sym = statistics.variance(by_strategy["symmetric"]["pnl"])
    v_as = statistics.variance(by_strategy["avellaneda_stoikov"]["pnl"])
    if v_sym > 0:
        reduction = 100.0 * (1.0 - v_as / v_sym)
        print(f"\nHEADLINE: PnL variance reduction (A-S vs symmetric): {reduction:.1f}%")
        print(f"          ({n_runs} paired seeds, identical flow per pair)")
    else:
        print("\nBoth variances ~0 (zero-volatility sanity mode): no headline to compute.")


if __name__ == "__main__":
    main()
