"""strategies.py — the two market-making strategies.

Both post one bid and one ask of fixed size around a quote center, with the
same half-spread. The ONLY difference is the center:

  * SymmetricMM        : center = mid                          (ignores inventory)
  * AvellanedaStoikovMM: center = reservation price
                       = mid - q * gamma * sigma^2 * (T - t)   (skews with inventory)

Long inventory (q > 0) lowers both quotes: the ask gets more attractive (shed
inventory faster), the bid less attractive (accumulate slower). Same average
edge, less inventory risk — the payoff is lower PnL variance, not higher mean.
"""

from __future__ import annotations

from dataclasses import dataclass


@dataclass
class Quote:
    bid: int
    ask: int


class SymmetricMM:
    """Baseline: quote mid +/- half_spread, ignore inventory."""

    name = "symmetric"

    def __init__(self, half_spread: int = 2):
        self.half_spread = half_spread

    def quotes(self, mid: int, inventory: int, time_left: float) -> Quote:
        return Quote(bid=mid - self.half_spread, ask=mid + self.half_spread)


class AvellanedaStoikovMM:
    """Simplified Avellaneda-Stoikov: quote around the reservation price.

    reservation = mid - q * gamma * sigma^2 * (T - t)

    gamma is risk aversion; sigma^2 * (T - t) is the variance of the mid over
    the remaining horizon. time_left is measured in remaining background
    events (the sim's clock), and sigma is the per-event mid std in ticks, so
    sigma^2 * time_left = expected mid variance (ticks^2) to the horizon.
    With the defaults (sigma=0.75, 4000-event runs), gamma=1e-4 gives a skew
    of ~0.1 tick per unit of inventory mid-run — gentle but persistent.
    """

    name = "avellaneda_stoikov"

    def __init__(self, half_spread: int = 2, gamma: float = 1e-4, sigma: float = 0.75):
        self.half_spread = half_spread
        self.gamma = gamma
        self.sigma = sigma

    def quotes(self, mid: int, inventory: int, time_left: float) -> Quote:
        reservation = mid - inventory * self.gamma * (self.sigma ** 2) * time_left
        center = int(round(reservation))
        return Quote(bid=center - self.half_spread, ask=center + self.half_spread)
