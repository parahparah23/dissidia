#!/usr/bin/env python3
"""The memory judgement of rollback_suite.py (no_memory_growth): one late step or noise is no leak, a leak is. Run: python3 test_rss_growth.py"""
import random
from rollback_suite import rss_growth

LIMIT = 30.0


def series(n, every=4.0, leak=0.0, noise=4.0, step=0.0, at=None, seed=0):
    r = random.Random(seed)
    return [(i * every, 400 + leak * i * every / 60 + r.uniform(-noise, noise) + (step if at is not None and i >= at else 0)) for i in range(n)]


# real windows that were no leak (29 Dec, mp_rb_hold_lag and mp_rb_ts_lead: a sample every 8 s)
for ys in ([394, 402, 397, 404, 407], [522, 527, 527, 620, 629], [529, 522, 527, 527, 620, 629]):
    assert rss_growth([(8 * i, y) for i, y in enumerate(ys)]) <= LIMIT, ys
for seed in range(200):
    assert rss_growth(series(8, seed=seed)) <= LIMIT                                    # 30 s of noise
    assert rss_growth(series(12, seed=seed, step=93, at=1 + seed % 11)) <= LIMIT        # one step anywhere
    assert rss_growth(series(12, seed=seed, leak=60)) > LIMIT                           # a leak of 1 MB/s in a short check
    assert rss_growth(series(12, seed=seed, leak=80, step=30, at=1 + seed % 11)) > LIMIT
    assert rss_growth(series(75, seed=seed, leak=12)) > 8.0                             # a soak (limit 8) sees a slow one
    assert rss_growth(series(75, seed=seed, leak=3)) <= 8.0
print('PASS rss_growth')
