"""DUB2 reference model: 2^m-FSK + Reed-Solomon over GF(2^m) + information-set decoder.

Channel model and test harness around the production codec lib/dub/dub2_codec.c.
The decoder looks for a codeword whose information density
i(c;y) = sum_k log2( M*L_k(c_k) / sum_t L_k(t) ) exceeds a threshold tau, which
bounds the false-decode probability by 2^(K*m - tau).

usage: python dub2.py demo
       python dub2.py sim m N K NP L snr_from snr_to step frames [tau [budget]]
         L = 0 AWGN, L >= 1 Rayleigh fading with the symbol energy in L bins
       python dub2.py noise m N K tau budget frames
"""
import ctypes
import os
import sys
import time
from multiprocessing import Pool
from pathlib import Path

import numpy as np
from scipy.special import i0e

POLY = {6: 0x43, 7: 0x89, 8: 0x11D, 9: 0x211, 10: 0x409, 11: 0x805, 12: 0x1053}
TF = 25.56      # frame time for a 30 s period, s
IP = ctypes.POINTER(ctypes.c_int)
FP = ctypes.POINTER(ctypes.c_float)


class RS:
    """Independent Python model of the code, used only to cross-check the C codec."""

    def __init__(self, m, N, K):
        q = 1 << m
        self.m, self.q, self.N, self.K = m, q, N, K
        exp = np.zeros(q - 1, dtype=np.int64)
        v = 1
        for i in range(q - 1):
            exp[i] = v
            v <<= 1
            if v & q:
                v ^= POLY[m]
        self.exp = exp
        self.log = np.zeros(q, dtype=np.int64)
        self.log[exp] = np.arange(q - 1)
        a = exp[:N]                                   # locators alpha^j
        self.LD = self.log[a[:, None] ^ a[None, :]]   # log(a_j - a_s); diagonal unused

    def reencode(self, S, v):
        """Codewords (B,N) taking values v (B,K) at positions S (B,K): Lagrange interpolation."""
        B, K = S.shape
        q1 = self.q - 1
        LDs = self.LD[:, S]                                   # (N,B,K)
        lognum = LDs.sum(2).T                                 # (B,N)
        LSS = self.LD[S[:, :, None], S[:, None, :]]           # (B,K,K)
        i = np.arange(K)
        LSS[:, i, i] = 0
        logden = LSS.sum(2)                                   # (B,K)
        e = (self.log[v] - logden)[:, :, None] + lognum[:, None, :] - LDs.transpose(1, 2, 0)
        t = self.exp[e % q1]
        t[v == 0] = 0
        c = np.bitwise_xor.reduce(t, axis=1)
        c[np.arange(B)[:, None], S] = v
        return c


def channel(c, M, g, L, rng):
    """Tone energies (N,M), noise power 1 per bin, Es/N0 = g."""
    n = np.arange(len(c))
    if L == 0:
        e = rng.exponential(size=(len(c), M))
        z = rng.normal(size=(len(c), 2)) / np.sqrt(2)
        z[:, 0] += np.sqrt(g)
        e[n, c] = (z ** 2).sum(1)
    else:
        e = rng.gamma(L, size=(len(c), M))
        e[n, c] *= 1 + g / L
    return e


def density(e, g, L):
    """Per-symbol information density of every tone, bits."""
    if L == 0:
        a = 2 * np.sqrt(g * e)
        ll = np.log(i0e(a)) + a
    else:
        ll = e * (g / L) / (1 + g / L)
    mx = ll.max(1, keepdims=True)
    return (ll - mx - np.log(np.exp(ll - mx).mean(1, keepdims=True))) / np.log(2)


_lib = None


def clib():
    """The production codec built as a DLL:
    gcc -O2 -shared -o dub2_codec.dll ../dub2_codec.c   (or set DUB2_DLL to its path)"""
    global _lib
    if _lib is None:
        _lib = ctypes.CDLL(os.environ.get("DUB2_DLL", str(Path(__file__).with_name("dub2_codec.dll"))))
        _lib.dub2_new.restype = ctypes.c_void_p
        _lib.dub2_new.argtypes = [ctypes.c_int] * 3
        _lib.dub2_encode.argtypes = [ctypes.c_void_p, IP, IP]
        _lib.dub2_decode.argtypes = [ctypes.c_void_p, FP, IP, IP, ctypes.c_float, ctypes.c_long,
                                     IP, ctypes.POINTER(ctypes.c_float), ctypes.POINTER(ctypes.c_long)]
    return _lib


class Codec:
    def __init__(self, m, N, K):
        self.m, self.q, self.N, self.K = m, 1 << m, N, K
        self.h = clib().dub2_new(m, K, N)
        assert self.h, "unsupported code parameters"

    def encode(self, msg):
        msg = np.ascontiguousarray(msg, dtype=np.int32)
        out = np.zeros(self.N, dtype=np.int32)
        clib().dub2_encode(self.h, msg.ctypes.data_as(IP), out.ctypes.data_as(IP))
        return out

    def decode(self, dens, tau, budget, ap=None):
        """ap: K candidate lists for the message symbols ([] = unknown).
        Returns (message or None, best information density seen, trials used)."""
        d = np.ascontiguousarray(dens, dtype=np.float32)
        msg = np.zeros(self.K, dtype=np.int32)
        met, tr = ctypes.c_float(), ctypes.c_long()
        apn = apv = None
        if ap is not None:
            n = np.array([len(a) for a in ap], dtype=np.int32)
            v = np.zeros((self.K, 8), dtype=np.int32)
            for i, a in enumerate(ap):
                v[i, :len(a)] = a
            apn, apv = n.ctypes.data_as(IP), v.ctypes.data_as(IP)
        ok = clib().dub2_decode(self.h, d.ctypes.data_as(FP), apn, apv, tau, int(budget),
                                msg.ctypes.data_as(IP), ctypes.byref(met), ctypes.byref(tr))
        return (msg if ok else None), met.value, tr.value


def trial(args):
    m, N, K, L, g, tau, budget, seed, frames = args
    rng = np.random.default_rng(seed)
    cd = Codec(m, N, K)
    ok = bad = ideal = trials = 0
    for _ in range(frames):
        msg = rng.integers(0, cd.q, K)
        c = cd.encode(msg)
        d = density(channel(c, cd.q, g, L, rng), g, L)
        ideal += d[np.arange(N), c].sum() > tau
        out, _, tr = cd.decode(d, tau, budget)
        trials += tr
        if out is not None:
            if (out == msg).all():
                ok += 1
            else:
                bad += 1
    return ok, bad, ideal, trials


def sim(m, N, K, NP, L, snrs, frames, tau, budget, pool):
    ts = TF / (N + NP)
    print(f"{1 << m}-FSK RS({N},{K}) +{NP} pilots, symbol {ts:.3f} s, tone spacing {1 / ts:.3f} Hz, "
          f"band {(1 << m) / ts:.0f} Hz, tau {tau} bits, budget {budget:.0e}, "
          f"{'AWGN' if L == 0 else f'Rayleigh {L} bin'}")
    for snr in snrs:
        g = 10 ** (snr / 10) * 2500 * ts
        per = max(1, frames // 14)
        t0 = time.time()
        r = np.sum(pool.map(trial, [(m, N, K, L, g, tau, budget, 1000 * s + int(snr * 100) % 997, per)
                                    for s in range(14)]), axis=0)
        n = per * 14
        print(f"  snr {snr:6.2f}  Es/N0 {10 * np.log10(g):5.2f} dB  decoded {r[0] / n:6.1%}  "
              f"false {r[1]}/{n}  ideal {r[2] / n:6.1%}  trials/frame {r[3] / n:9.0f}  "
              f"{(time.time() - t0) * 14 / n * 1000:6.1f} ms/frame", flush=True)


def noise_trial(args):
    m, N, K, tau, budget, seed, frames = args
    rng = np.random.default_rng(seed)
    cd = Codec(m, N, K)
    return sum(cd.decode(density(rng.exponential(size=(N, cd.q)), 6.3, 0), tau, budget)[0] is not None
               for _ in range(frames))


def noise_test(m, N, K, tau, budget, frames, pool):
    """False decodes on pure noise (densities computed for a nominal Es/N0 of 8 dB)."""
    r = pool.map(noise_trial, [(m, N, K, tau, budget, s, frames // 14) for s in range(14)])
    print(f"noise only: {sum(r)} false decodes in {frames // 14 * 14} frames, tau {tau}, budget {budget:.0e}")


def demo():
    rng = np.random.default_rng(0)
    for m, N, K in ((8, 26, 10), (10, 20, 8)):
        cd = Codec(m, N, K)
        rs = RS(m, N + K, K)
        msg = rng.integers(0, cd.q, K)
        c = cd.encode(msg)
        full = np.concatenate([msg, c])
        S = np.array([rng.permutation(N + K)[:K] for _ in range(50)])
        assert (rs.reencode(S, full[S]) == full).all()        # any K symbols rebuild the codeword
        tau = K * m + 13
        d = density(channel(c, cd.q, 30.0, 0, rng), 30.0, 0)
        out, met, _ = cd.decode(d, tau, 1e5)
        assert (out == msg).all() and met > tau               # strong signal decodes
        noise = density(rng.exponential(size=(N, cd.q)), 6.3, 0)
        assert cd.decode(noise, tau, 1e5)[0] is None          # noise does not
        ap = [[int(x)] for x in msg[:K - 2]] + [[], []]       # most of the message known a priori
        tap = 2 * m + 13
        while True:                                           # a frame too weak for a blind decode...
            d = density(channel(c, cd.q, 3.0, 0, rng), 3.0, 0)
            if tap + 5 < d[np.arange(N), c].sum() < tau - 5:
                break
        assert cd.decode(d, tau, 1e5)[0] is None
        out, _, _ = cd.decode(d, tap, 1e5, ap)                # ...decodes with the a-priori symbols
        assert out is not None and (out == msg).all()
    print("self-check ok")


if __name__ == "__main__":
    if sys.argv[1] == "demo":
        demo()
    elif sys.argv[1] == "noise":
        m, N, K = map(int, sys.argv[2:5])
        with Pool(14) as p:
            noise_test(m, N, K, float(sys.argv[5]), float(sys.argv[6]), int(sys.argv[7]), p)
    else:
        m, N, K, NP, L = map(int, sys.argv[2:7])
        a, b, st = map(float, sys.argv[7:10])
        frames = int(sys.argv[10])
        tau = float(sys.argv[11]) if len(sys.argv) > 11 else K * m + 13
        budget = float(sys.argv[12]) if len(sys.argv) > 12 else 1e5
        with Pool(14) as p:
            sim(m, N, K, NP, L, np.arange(a, b + 1e-9, st), frames, tau, budget, p)
