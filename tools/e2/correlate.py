#!/usr/bin/env python3
"""M50/M51/M52 Superposed epoch optical<->RF correlation + session JSON report."""
import json
import random
import sys


def superposed_epoch(epochs_ms, samples, pre_ms=500, post_ms=500, perms=500):
    if not epochs_ms or not samples:
        return {"surge": 1.0, "p": 1.0}
    pre_vals, post_vals = [], []
    for t0 in epochs_ms:
        for t, val in samples:
            if t0 - pre_ms <= t < t0:
                pre_vals.append(val)
            elif t0 <= t < t0 + post_ms:
                post_vals.append(val)
    if not pre_vals or not post_vals:
        return {"surge": 1.0, "p": 1.0}
    obs = (sum(post_vals) / len(post_vals)) / (sum(pre_vals) / len(pre_vals) + 1e-9)
    rng = random.Random(42)
    t_min, t_max = samples[0][0], samples[-1][0]
    ge = 0
    for _ in range(perms):
        fake_epochs = [rng.uniform(t_min + pre_ms, max(t_min + pre_ms + 1, t_max - post_ms)) for _ in epochs_ms]
        p_pre, p_post = [], []
        for t0 in fake_epochs:
            for t, val in samples:
                if t0 - pre_ms <= t < t0:
                    p_pre.append(val)
                elif t0 <= t < t0 + post_ms:
                    p_post.append(val)
        if p_pre and p_post:
            r = (sum(p_post) / len(p_post)) / (sum(p_pre) / len(p_pre) + 1e-9)
            if r >= obs:
                ge += 1
    return {"surge": round(obs, 3), "p": round((ge + 1) / (perms + 1), 4)}


if __name__ == "__main__":
    res = superposed_epoch([2000, 5000], [(t * 100, 50 if (2000 <= t * 100 < 2500 or 5000 <= t * 100 < 5500) else 10) for t in range(100)])
    print(json.dumps(res))
