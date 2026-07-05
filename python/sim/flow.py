"""flow.py — synthetic order flow (Poisson arrivals, random-walk mid).

The whole flow for a run is pre-generated from a seed, independent of any
strategy, so both strategies in a paired comparison replay the *identical*
message stream (the methodology point that makes the variance comparison
meaningful).

Events:
  * arrival times: Poisson process with intensity lam (exponential gaps)
  * mid price: random walk with per-step std sigma (in ticks), carried at
    each arrival
  * event mix: ~60% passive limit adds, ~30% cancels, ~10% aggressive
    (market) orders — same proportions as the C++ benchmark
"""

from __future__ import annotations

import math
import random
from dataclasses import dataclass, field

# Event kinds
ADD, CANCEL, MARKET = 0, 1, 2

# Sides (match the C++ binding constants)
BUY, SELL = 0, 1


@dataclass
class FlowConfig:
    n_events: int = 4000        # background messages per run
    lam: float = 50.0           # arrivals per unit time (Poisson intensity)
    mid0: int = 10000           # initial mid, in ticks
    sigma: float = 0.75         # random-walk std per arrival, in ticks
    max_offset: int = 6         # passive adds land 1..max_offset ticks behind mid
    size_mean: float = 8.0      # geometric order-size mean
    p_add: float = 0.60
    p_cancel: float = 0.30      # remainder is aggressive
    market_size_mean: float = 12.0


@dataclass
class FlowEvent:
    t: float          # arrival time
    mid: int          # fundamental mid at this arrival (ticks)
    kind: int         # ADD / CANCEL / MARKET
    side: int         # BUY / SELL (ADD: resting side; MARKET: taker side)
    offset: int       # ADD: ticks away from mid (passive)
    size: int         # order quantity
    u: float          # uniform draw used to pick which live order to cancel


@dataclass
class Flow:
    config: FlowConfig
    seed: int
    events: list[FlowEvent] = field(default_factory=list)

    @property
    def final_mid(self) -> int:
        return self.events[-1].mid if self.events else self.config.mid0

    @property
    def horizon(self) -> float:
        return self.events[-1].t if self.events else 0.0


def _geometric(rng: random.Random, mean: float) -> int:
    """Geometric size >= 1 with the given mean."""
    p = 1.0 / mean
    return max(1, math.ceil(math.log(1.0 - rng.random()) / math.log(1.0 - p)))


def generate(seed: int, config: FlowConfig | None = None) -> Flow:
    """Deterministically generate one run's worth of background flow."""
    cfg = config or FlowConfig()
    rng = random.Random(seed)
    events: list[FlowEvent] = []

    t = 0.0
    mid = float(cfg.mid0)
    for _ in range(cfg.n_events):
        t += rng.expovariate(cfg.lam)              # Poisson arrival gap
        mid += rng.gauss(0.0, cfg.sigma)           # random-walk mid
        mid = min(max(mid, 100.0), 2.0 * cfg.mid0 - 100.0)  # keep in book range
        mid_ticks = int(round(mid))

        roll = rng.random()
        if roll < cfg.p_add:
            kind = ADD
            side = BUY if rng.random() < 0.5 else SELL
            offset = rng.randint(1, cfg.max_offset)
            size = _geometric(rng, cfg.size_mean)
        elif roll < cfg.p_add + cfg.p_cancel:
            kind = CANCEL
            side = 0
            offset = 0
            size = 0
        else:
            kind = MARKET
            side = BUY if rng.random() < 0.5 else SELL
            offset = 0
            size = _geometric(rng, cfg.market_size_mean)

        events.append(FlowEvent(t=t, mid=mid_ticks, kind=kind, side=side,
                                offset=offset, size=size, u=rng.random()))

    return Flow(config=cfg, seed=seed, events=events)
