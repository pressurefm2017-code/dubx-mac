"""DUB reference codec: Q-ary repeat-accumulate codes over GF(64) + batch BP decoder.

The same decoder runs both the DUB code and Q65's QRA(15,65) code (tables read
from lib/qra/q65), so the two can be compared on an identical channel.
"""
import re
from pathlib import Path

import numpy as np
from scipy.special import i0e

Q = 64
# GF(64), primitive polynomial x^6 + x + 1 (same field as Q65)
EXP = np.zeros(63, dtype=np.int64)
_v = 1
for _i in range(63):
    EXP[_i] = _v
    _v <<= 1
    if _v & 64:
        _v ^= 0x43
LOG = np.zeros(Q, dtype=np.int64)
LOG[EXP] = np.arange(63)
# MUL[h, x] = alpha^h * x
MUL = np.zeros((63, Q), dtype=np.int64)
for _h in range(63):
    MUL[_h, 1:] = EXP[(LOG[1:] + _h) % 63]
DIV = np.zeros_like(MUL)            # DIV[h, y] = y / alpha^h
for _h in range(63):
    DIV[_h, MUL[_h]] = np.arange(Q)
# Walsh-Hadamard matrix: convolution over GF(2)^6 becomes a product
HAD = np.array([[1.0]])
for _ in range(6):
    HAD = np.block([[HAD, HAD], [HAD, -HAD]])


class QraCode:
    """x[K] info symbols; parity p[k] = p[k-1] + alpha^w[k] * x[a[k]], k < NC.
    Entry NC of (a, w) terminates the accumulator at zero (one more check)."""

    def __init__(self, K, acc_idx, acc_wlog, punct=(), terminated=True):
        self.K = K
        self.a = np.asarray(acc_idx)
        self.w = np.asarray(acc_wlog)
        self.NC = len(self.a) - 1 if terminated else len(self.a)
        nchk = len(self.a)
        self.V = K + self.NC
        self.punct = list(punct)
        self.sent = np.array([v for v in range(self.V) if v not in self.punct])
        ev, ec, eh = [], [], []
        for k in range(nchk):
            ev.append(self.a[k]); ec.append(k); eh.append(self.w[k])
            if k > 0:
                ev.append(K + k - 1); ec.append(k); eh.append(0)
            if k < self.NC:
                ev.append(K + k); ec.append(k); eh.append(0)
        self.ev, self.ec, self.eh = map(np.array, (ev, ec, eh))
        E = len(ev)
        self.E = E
        self.chk_edges = np.full((nchk, 3), E)      # E = dummy edge
        fill = np.zeros(nchk, dtype=int)
        self.eslot = np.zeros(E, dtype=int)
        for e, c in enumerate(ec):
            self.chk_edges[c, fill[c]] = e
            self.eslot[e] = fill[c]
            fill[c] += 1
        maxd = np.bincount(self.ev, minlength=self.V).max()
        self.var_edges = np.full((self.V, maxd), E)
        fill = np.zeros(self.V, dtype=int)
        for e, v in enumerate(ev):
            self.var_edges[v, fill[v]] = e
            fill[v] += 1

    def encode(self, x):
        """x: (..., K) ints -> full codeword (..., V) including punctured symbols."""
        x = np.asarray(x)
        y = np.zeros(x.shape[:-1] + (self.V,), dtype=np.int64)
        y[..., :self.K] = x
        chk = np.zeros(x.shape[:-1], dtype=np.int64)
        for k in range(self.NC):
            chk = chk ^ MUL[self.w[k], x[..., self.a[k]]]
            y[..., self.K + k] = chk
        return y

    def syndrome_ok(self, xhat):
        """xhat: (B, V) -> bool (B,) all checks satisfied."""
        t = MUL[self.eh[None, :], xhat[:, self.ev]]            # (B, E)
        t = np.concatenate([t, np.zeros((len(t), 1), dtype=np.int64)], axis=1)
        s = t[:, self.chk_edges]
        return ((s[..., 0] ^ s[..., 1] ^ s[..., 2]) == 0).all(axis=1)

    def decode(self, logp_sent, max_iter=100):
        """logp_sent: (B, n_sent, 64) channel log-likelihoods of the sent symbols.
        Returns (xhat (B, V), ok (B,), iters (B,))."""
        B = logp_sent.shape[0]
        prior = np.zeros((B, self.V, Q))
        prior[:, self.sent] = logp_sent - logp_sent.max(axis=-1, keepdims=True)
        out = np.zeros((B, self.V), dtype=np.int64)
        ok = np.zeros(B, dtype=bool)
        iters = np.full(B, max_iter)
        alive = np.arange(B)
        logr = np.zeros((B, self.E + 1, Q))                    # c2v, last = dummy
        permv2c = DIV[self.eh]                                 # (E, 64)
        permc2v = MUL[self.eh]
        ar = np.arange(self.E)[:, None]
        for it in range(max_iter):
            L = prior + logr[:, self.var_edges].sum(axis=2)    # (b, V, 64)
            xhat = L.argmax(axis=-1)
            good = self.syndrome_ok(xhat)
            if good.any():
                out[alive[good]] = xhat[good]
                ok[alive[good]] = True
                iters[alive[good]] = it
                keep = ~good
                alive, prior, logr, L = alive[keep], prior[keep], logr[keep], L[keep]
                if len(alive) == 0:
                    break
            m = L[:, self.ev] - logr[:, :self.E]               # v2c, log domain
            m = np.exp(m - m.max(axis=-1, keepdims=True))
            m = m[:, ar, permv2c]                              # value domain h*x
            F = m @ HAD
            F = np.concatenate([F, np.ones((len(F), 1, Q))], axis=1)
            Fs = F[:, self.chk_edges]                          # (b, C, 3, 64)
            G = np.stack([Fs[:, :, 1] * Fs[:, :, 2],
                          Fs[:, :, 0] * Fs[:, :, 2],
                          Fs[:, :, 0] * Fs[:, :, 1]], axis=2)
            r = G[:, self.ec, self.eslot] @ HAD                # (b, E, 64)
            r = np.maximum(r, 1e-30 * r.max(axis=-1, keepdims=True))
            r = r[:, ar, permc2v]
            logr[:, :self.E] = np.log(r / r.max(axis=-1, keepdims=True))
        if len(alive):
            out[alive] = xhat[~good] if good.any() else xhat
        return out, ok, iters


def decode_guess(code, logp, n_vars=6, n_vals=4, max_iter=50):
    """BP, then for frames that fail: pin each of the n_vars least reliable sent symbols
    to each of its n_vals most likely values and rerun BP; keep the converged codeword
    with the best channel metric. (A CRC must still confirm the winner.)"""
    xhat, ok, iters = code.decode(logp, max_iter)
    bad = np.flatnonzero(~ok)
    if len(bad) == 0 or n_vars == 0:
        return xhat, ok, iters
    lp = logp[bad]                                            # (F, n, 64)
    srt = np.sort(lp, axis=-1)
    weak = np.argsort(srt[..., -1] - srt[..., -2], axis=1)[:, :n_vars]      # (F, n_vars)
    F, T = len(bad), n_vars * n_vals
    trial = np.repeat(lp[:, None], T, axis=1)                 # (F, T, n, 64)
    for i in range(n_vars):
        vals = np.argsort(np.take_along_axis(lp, weak[:, i, None, None], 1)[:, 0], axis=-1)[:, ::-1][:, :n_vals]
        for j in range(n_vals):
            pin = np.full((F, Q), -1e3)
            pin[np.arange(F), vals[:, j]] = 0.0
            trial[np.arange(F), i * n_vals + j, weak[:, i]] = pin
    xt, okt, _ = code.decode(trial.reshape(F * T, lp.shape[1], Q), max_iter)
    xt, okt = xt.reshape(F, T, -1), okt.reshape(F, T)
    score = np.take_along_axis(lp[:, None], xt[:, :, code.sent, None], 3)[..., 0].sum(-1)
    score[~okt] = -np.inf
    best = score.argmax(axis=1)
    hit = okt.any(axis=1)
    xhat[bad[hit]] = xt[np.arange(F), best][hit]
    ok[bad[hit]] = True
    return xhat, ok, iters


def load_q65_code():
    src = (Path(__file__).resolve().parents[2] / "qra" / "q65" / "qra15_65_64_irr_e23.c").read_text()

    def table(name):
        body = re.search(name + r"\[[^\]]*\]\s*=\s*\{([^}]*)\}", src).group(1)
        return [int(t) for t in body.replace("\n", " ").split(",") if t.strip()]

    return QraCode(15, table("qra_acc_input_idx"), table("qra_acc_input_wlog"), punct=(13, 14))


def make_dub_code(n_sent=74, K=15, punct=(13, 14), seed=1, spacing=9):
    """Random terminated Q-ary RA code: n_sent transmitted symbols.
    The punctured (CRC) symbols get the extra repeats."""
    rng = np.random.default_rng(seed)
    NC = n_sent - (K - len(punct))          # parity symbols
    term = (NC + 1) // K >= 3               # terminating needs >= 3 repeats per symbol
    n_in = NC + 1 if term else NC           # accumulator inputs
    deg = np.full(K, n_in // K)
    extra = n_in - deg.sum()
    order = list(punct) + [i for i in rng.permutation(K) if i not in punct]
    for i in order[:extra]:
        deg[i] += 1
    while True:                             # spread repeats along the chain
        left, a = deg.copy(), []
        for k in range(n_in):
            cand = [i for i in range(K) if left[i] and i not in a[-spacing:]]
            if not cand:
                break
            top = max(left[c] for c in cand)
            i = rng.choice([c for c in cand if left[c] >= top - 1])
            a.append(i); left[i] -= 1
        if len(a) == n_in:
            break
    a = np.array(a)
    w = np.zeros(n_in, dtype=np.int64)
    if not term:
        return QraCode(K, a, rng.integers(0, 63, n_in), punct, terminated=False)
    for i in range(K):                      # weights of each symbol sum to 0 -> chain terminates
        pos = np.flatnonzero(a == i)
        while True:
            g = EXP[rng.integers(0, 63, len(pos) - 1)]
            last = np.bitwise_xor.reduce(g)
            if last and len(set(g) | {last}) == len(pos):
                break
        w[pos[:-1]] = LOG[g]; w[pos[-1]] = LOG[last]
    return QraCode(K, a, w, punct)


def channel_logp(code, x, esn0, rng, fading=False):
    """Noncoherent 64-FSK. Returns log-likelihoods (B, n_sent, 64) for codewords x (B, V).
    fading=True: independent Rayleigh fading per symbol (fully spread channel)."""
    tx = x[:, code.sent]
    B, n = tx.shape
    y = (rng.standard_normal((B, n, Q)) + 1j * rng.standard_normal((B, n, Q))) / np.sqrt(2)
    amp = np.sqrt(esn0)
    if fading:
        g = (rng.standard_normal((B, n)) + 1j * rng.standard_normal((B, n))) / np.sqrt(2)
    else:
        g = np.exp(2j * np.pi * rng.random((B, n)))
    np.put_along_axis(y, tx[..., None], np.take_along_axis(y, tx[..., None], 2) + (amp * g)[..., None], 2)
    if fading:
        return np.abs(y) ** 2 * esn0 / (1 + esn0)
    z = 2 * amp * np.abs(y)
    return np.log(i0e(z)) + z


def fer(code, snr_db, ts=0.3, frames=400, seed=0, fading=False, max_iter=100, guess=None):
    """Frame error rate at SNR (dB in 2500 Hz) for symbol length ts, perfect sync."""
    rng = np.random.default_rng(seed)
    esn0 = 10 ** (snr_db / 10) * 2500 * ts
    msg = rng.integers(0, Q, (frames, code.K))
    x = code.encode(msg)
    lp = channel_logp(code, x, esn0, rng, fading)
    if guess:
        xhat, ok, iters = decode_guess(code, lp, *guess)
    else:
        xhat, ok, iters = code.decode(lp, max_iter)
    right = ok & (xhat[:, :code.K] == msg).all(axis=1)
    return 1 - right.mean(), (ok & ~right).mean(), iters[ok].mean() if ok.any() else 0


if __name__ == "__main__":
    q65, dub = load_q65_code(), make_dub_code()
    rng = np.random.default_rng(5)
    for c in (q65, dub):                    # self-check: encoder output satisfies every check
        cw = c.encode(rng.integers(0, Q, (50, c.K)))
        assert c.syndrome_ok(cw).all(), "encoder/parity mismatch"
        xh, ok, _ = c.decode(channel_logp(c, cw, 100.0, rng))
        assert ok.all() and (xh == cw).all(), "clean decode failed"
    print("self-check ok: Q65 sent", len(q65.sent), " DUB sent", len(dub.sent))
