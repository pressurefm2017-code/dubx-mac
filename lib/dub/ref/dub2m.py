"""DUB2 on a channel with large Doppler spread (microwave EME): model of the "split symbol" frames.

A code symbol of GF(1024) is sent as 10/b tones of 2^b-FSK ("parts").  A tone smeared over
B Hz and lasting Ts seconds is L = max(1, B*Ts) independent Rayleigh cells; the receiver adds
their energies.  The likelihood of a code symbol is the product of the likelihoods of its
parts, so the production soft decoder (dub2_codec.c) is used unchanged.

usage: python dub2m.py b N spread_hz period_s snr_from snr_to step frames [budget [pilot_fraction]]
       python dub2m.py bound spread_hz period_s      (random-coding estimate, square-law receiver)
Perfect synchronisation is assumed; SNR is in 2500 Hz.
"""
import sys
import time
from multiprocessing import Pool

import numpy as np

from dub2 import Codec

K, M = 8, 10
TAU = 96.0


def frame_time(period):
    return 25.56 * period / 30.0


def trial(args):
    b, N, L, g, budget, seed, frames = args
    rng = np.random.default_rng(seed)
    cd = Codec(M, N, K)
    parts, q = M // b, 1 << b
    shift = [b * (parts - 1 - p) for p in range(parts)]
    ok = bad = ideal = 0
    w = (g / L) / (1 + g / L)
    for _ in range(frames):
        msg = rng.integers(0, cd.q, K)
        c = cd.encode(msg)
        e = rng.gamma(L, size=(N, parts, q))
        for p in range(parts):
            e[np.arange(N), p, (c >> shift[p]) & (q - 1)] *= 1 + g / L
        ll = np.zeros((N, cd.q))
        v = np.arange(cd.q)
        for p in range(parts):
            ll += (e[:, p, :] * w)[:, (v >> shift[p]) & (q - 1)]
        mx = ll.max(1, keepdims=True)
        d = (ll - mx - np.log(np.exp(ll - mx).mean(1, keepdims=True))) / np.log(2)
        ideal += d[np.arange(N), c].sum() > TAU
        out, _, _ = cd.decode(d, TAU, budget)
        if out is not None:
            if (out == msg).all():
                ok += 1
            else:
                bad += 1
    return ok, bad, ideal


def main():
    if sys.argv[1] == "bound":
        B, period = float(sys.argv[2]), float(sys.argv[3])
        n = B * frame_time(period) * 0.87
        gam = np.sqrt(4 * 80 * np.log(2) / n)          # pairwise error Q(gam*sqrt(n/2)), 2^80 codewords
        print(f"spread {B} Hz, {period} s: per-cell SNR {gam:.3f}, threshold about "
              f"{10 * np.log10(gam * B / 2500):.1f} dB (valid while per-cell SNR << 1)")
        return
    b, N = int(sys.argv[1]), int(sys.argv[2])
    B, period = float(sys.argv[3]), float(sys.argv[4])
    lo, hi, step, frames = float(sys.argv[5]), float(sys.argv[6]), float(sys.argv[7]), int(sys.argv[8])
    budget = int(float(sys.argv[9])) if len(sys.argv) > 9 else 200000
    pf = float(sys.argv[10]) if len(sys.argv) > 10 else 0.13
    ts = frame_time(period) * (1 - pf) / (N * (M // b))
    L = max(1.0, B * ts)
    print(f"{M // b} x {1 << b}-FSK per code symbol, RS({N},{K}), part {ts:.3f} s, spread {B} Hz -> {L:.1f} cells "
          f"per part, tone spacing >= {max(B, 1 / ts):.1f} Hz, band >= {(1 << b) * max(B, 1 / ts):.0f} Hz, "
          f"pilots {pf:.0%}, budget {budget:.0e}")
    with Pool(14) as pool:
        for snr in np.arange(lo, hi + 1e-9, step):
            g = 10 ** (snr / 10) * 2500 * ts
            per = max(1, frames // 14)
            t0 = time.time()
            r = np.sum(pool.map(trial, [(b, N, L, g, budget, 1000 * s + int(abs(snr) * 100) % 997, per)
                                        for s in range(14)]), axis=0)
            n = per * 14
            print(f"  snr {snr:6.2f}  decoded {r[0] / n:6.1%}  false {r[1]}/{n}  ideal {r[2] / n:6.1%}  "
                  f"{(time.time() - t0) * 14 / n * 1000:6.0f} ms/frame", flush=True)


if __name__ == "__main__":
    main()
