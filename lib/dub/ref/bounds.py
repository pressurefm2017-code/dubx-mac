"""Random-coding (dependence-testing) bound for noncoherent M-FSK frames.

Question answered: with a fixed frame time and payload, which alphabet size and
symbol count can a near-ML decoder of a good code reach?  Thresholds are the SNR
(dB in 2500 Hz) where the bound on frame error rate crosses 0.5.

usage: python bounds.py            (prints tables; takes a few minutes)
"""
import sys
from functools import lru_cache
from multiprocessing import Pool

import numpy as np
from scipy.special import i0e

TF = 25.56          # frame time of a 30 s period, s
rng = np.random.default_rng(1)


@lru_cache(maxsize=None)
def pool(M, L, gdb10, n=60_000):
    """n samples of per-symbol information density, nats.
    L=0: AWGN.  L>=1: Rayleigh fading, energy split over L independent bins."""
    g = 10 ** (gdb10 / 100)
    out = np.empty(n)
    step = max(1, 2_000_000 // M)
    for s in range(0, n, step):
        m = min(step, n - s)
        if L == 0:
            e = rng.exponential(size=(m, M))
            z = rng.normal(size=(m, 2)) / np.sqrt(2)
            z[:, 0] += np.sqrt(g)
            e[:, 0] = (z ** 2).sum(1)
            a = 2 * np.sqrt(g * e)
            ll = np.log(i0e(a)) + a
        else:
            gl = g / L
            e = rng.gamma(L, size=(m, M))
            e[:, 0] *= 1 + gl
            ll = e * gl / (1 + gl)
        mx = ll.max(1)
        out[s:s + m] = ll[:, 0] - mx - np.log(np.exp(ll - mx[:, None]).mean(1))
    return out


def fer_bound(M, L, N, K, gdb, frames=40_000):
    p = pool(M, L, round(gdb * 10))
    i = p[rng.integers(0, len(p), size=(frames, N))].sum(1)
    return np.exp(-np.maximum(0.0, i - (K - 1) * np.log(2))).mean()


def threshold(M, L, N, K, target=0.5):
    """Es/N0 (dB) where the bound equals target, to 0.1 dB."""
    lo, hi = -5.0, 30.0
    while hi - lo > 0.11:
        mid = round((lo + hi) / 2, 1)
        if fer_bound(M, L, N, K, mid) > target:
            lo = mid
        else:
            hi = mid
    return hi


def snr(gdb, nsym_total, tf=TF):
    return gdb - 10 * np.log10(2500 * tf / nsym_total)


def row(args):
    M, L, K, Ns = args
    return M, L, [threshold(M, L, N, K) for N in Ns]


def demo():
    # 64-FSK at high SNR carries 6 bits/symbol; at zero SNR nothing
    assert abs(pool(64, 0, 250).mean() / np.log(2) - 6) < 0.05
    assert abs(pool(64, 0, -400).mean()) < 0.05
    assert fer_bound(64, 0, 63, 78, 10.0) < 1e-3 < 0.9 < fer_bound(64, 0, 63, 78, 0.0)
    print("self-check ok")


if __name__ == "__main__":
    if "demo" in sys.argv:
        demo()
        sys.exit()
    K = 90
    Ns = [12, 14, 16, 18, 20, 24, 28, 32, 40, 63]
    Ms = [64, 128, 256, 512, 1024, 2048, 4096]
    Ls = [0, 1, 2]
    with Pool(7) as p:
        res = p.map(row, [(M, L, K, Ns) for L in Ls for M in Ms], chunksize=1)
        ref = p.map(row, [(64, L, 78, [63]) for L in Ls], chunksize=1)
    names = {0: "AWGN", 1: "Rayleigh, 1 bin", 2: "Rayleigh, 2 bins", 4: "Rayleigh, 4 bins"}
    for L in Ls:
        print(f"\n== {names[L]}: threshold SNR, dB/2500 Hz, K={K} bits, "
              f"{TF} s of data symbols only (no pilots) ==")
        print("   M  " + "".join(f"  N={N:<3d}" for N in Ns))
        for M, l, th in res:
            if l == L:
                print(f"{M:5d} " + "".join(f"{snr(g, N):7.2f}" for g, N in zip(th, Ns)))
        g = [t for M, l, t in ref if l == L][0][0]
        print(f"Q65 frame (64-FSK, 63 data + 22 sync, K=78, 25.5 s): {snr(g, 85, 25.5):.2f}")
        print(f"DUB1 frame (64-FSK, 63 data + 8 pilots, K=78): {snr(g, 71):.2f}")
