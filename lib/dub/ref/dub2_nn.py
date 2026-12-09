"""DUB2 neural tone likelihood: small MLPs that look at the cell and its 8 neighbours in
frequency (quarter-bin steps) and output the log-likelihood ratio 'a tone is centred here' vs
noise.  Two networks per frame variant, one trained on Doppler spreads below 1 Hz and one on
1-3 Hz; they are tried as channel models next to (or instead of) dub2_wave.MODELS.  Trained on
the prototype's own simulator to maximise the information density of the transmitted tone,
the quantity the decoder thresholds.  Weights and exact input definition: dub2_nn_weights.txt.
The simulator and receiver here are those of dub2_wave.py plus the tone scrambler of dub2.f90.

usage: python dub2_nn.py demo
       python dub2_nn.py gen FRAMES OUT.npz          training cells (spread 0-3 Hz, SNR near threshold)
       python dub2_nn.py train DATA.npz ...          fit, report held-out density, write dub2_nn_weights.txt
       python dub2_nn.py proxy FSPREAD SNR FRAMES [WEIGHTS]   density of the true codeword, perfect sync
       python dub2_nn.py eval FSPREAD SNR FRAMES [WEIGHTS]    paired comparison through the blind receiver
       python dub2_nn.py noise FRAMES [WEIGHTS]      false decodes on noise + calibration
       set DUB2_VARIANT=B for the 46-symbol frame (as in dub2_wave.py); 'train' wants data of both
"""
import sys
import time
from multiprocessing import Pool
from pathlib import Path

import numpy as np
from scipy.special import i0e, logsumexp, softmax
from scipy.stats import binomtest

from dub2 import Codec
from dub2_wave import (DATA_POS, FS, HOP, K, M, M_BITS, MODELS, N, NPER, NS, NSPS, PAD, SYNC_MODELS, TAU,
                       candidates, dens_at, fade, frame_tones, spectrogram, sync_metric, tone_ll, transmit)

WEIGHTS = Path(__file__).with_name("dub2_nn_weights.txt")
NPROC = 6
DB = np.arange(-PAD, PAD + 1)                     # inputs: the cells b-4 .. b+4 of the row of the cell
HIDDEN = (16, 8)
CLASSES = {"lo": (0.0, 1.0), "hi": (1.0, 9.9)}    # Doppler spread (Hz, 30 s period) each network is trained on
NH, NU = 48, 16                                   # wrong tones stored per symbol: NH strongest, NU random others
LOGW = np.log(np.r_[np.ones(1 + NH), np.full(NU, (M - 1 - NH) / NU)])   # ... the latter stand for all the rest
NM = len(MODELS)
# Data symbol k is sent on tone (code symbol XOR SCR[k]), as dub2.f90 does (same table).  dub2_wave.py
# sends the code symbols as they are; then a frame heard one symbol late is again a codeword (the
# code is cyclic) and decodes as a wrong message.
SCR = np.array([309, 26, 488, 720, 785, 736, 677, 849, 620, 166, 361, 182, 715, 719, 799, 820, 464, 644, 197, 941,
                972, 759, 1017, 98, 900, 48, 246, 529, 699, 192, 154, 81, 557, 940, 507, 163, 892, 526, 845, 798])[:N]

HEADER = """# DUB2 neural tone likelihood, written by dub2_nn.py train.
#
# S(j, b) = spectrogram energy with the noise normalised to mean 1.  j = time index in steps of
# 1/8 symbol (the FFT window of row j starts at sample j*nsps/8, is one symbol long, no taper);
# b = frequency index in steps of 1/(4 Ts), Ts = symbol length (FFT zero-padded 4 times).
# Input of the cell (j, b), 9 numbers: x[k] = sqrt(S(j, b + db[k])), k = 1..9, db as in the 'db'
# line below (b wraps around at the ends of the spectrum).  No other normalisation: the scaling
# is folded into the first layer.
# Network: h = x; for every layer but the last h = max(0, W h + c); the last layer gives one
# number ll = W h + c, the natural-log likelihood ratio 'a tone is centred on cell (j, b)' against
# noise, offset so that exp(ll) averages 1 over noise cells (the decoder ignores the offset).
# Use as one more channel model: for the frame symbol s (0-based, pilots counted) and tone t of
# a candidate (j0, b0) take ll at the cell (j0 + 8 s, b0 + 4 mult t), mult = tone spacing
# multiplier, then form the information densities exactly as for the other models.
# Trained at mult = 1 near the decode threshold: symbol Es/N0 about 6-13 dB (23 symbols) and
# 5-9 dB (46 symbols).
# One block per network: 'net SYMBOLS CLASS n_in n_hidden ... 1'.  SYMBOLS = 23 or 46: the frame
# variant the network is for.  CLASS = Doppler spread it was trained on: lo = 0-1 Hz, hi = 1-3 Hz
# for a 30 s period, i.e. spread * Ts below / above 1.12 (23 symbols) or 0.56 (46 symbols); both
# networks of the variant are tried.  Then for each layer: n_out rows of n_in numbers (W), one
# row of n_out numbers (c).
"""


def forward(layers, x):
    for W, c in layers[:-1]:
        x = np.maximum(x @ W.T + c, 0)
    return (x @ layers[-1][0].T + layers[-1][1])[..., 0]


def nn_ll(layers, spec, rows, cols):
    """Network output for the cells spec[rows, cols] (rows and cols broadcast)."""
    return forward(layers, np.sqrt(spec[rows[..., None], (cols[..., None] + DB) % spec.shape[1]]))


def nn_dens(layers, spec, j, b, sub):
    """dub2_wave.dens_at for a network."""
    x = nn_ll(layers, spec, (j + 8 * np.array(DATA_POS))[:, None], b + PAD * sub * np.arange(M)[None, :])
    mx = x.max(1, keepdims=True)
    return (x - mx - np.log(np.exp(x - mx).mean(1, keepdims=True))) / np.log(2)


def save(nets, path):
    """nets = {frame symbols: [layers of each class]}, layers = [(W, c)]."""
    with open(path, "w") as f:
        f.write(HEADER + "db " + " ".join(map(str, DB)) + "\n")
        for ns, per_class in nets.items():
            for cls, layers in zip(CLASSES, per_class):
                f.write(f"net {ns} {cls} " + " ".join(str(n) for n in [layers[0][0].shape[1]] +
                                                      [len(c) for _, c in layers]) + "\n")
                for W, c in layers:
                    np.savetxt(f, W, fmt="%.8g")
                    np.savetxt(f, c[None], fmt="%.8g")


def load(path=WEIGHTS):
    nets, v = {}, None
    for r in (ln.split() for ln in open(path) if ln.strip() and ln[0] not in "#d"):
        if r[0] == "net":
            v = []
            nets.setdefault(int(r[1]), []).append(([int(s) for s in r[3:]], v))
        else:
            v += map(float, r)
    out = {}
    for ns, per_class in nets.items():
        for sizes, v in per_class:
            v, layers = np.array(v), []
            for a, b in zip(sizes, sizes[1:]):
                layers.append((v[:a * b].reshape(b, a), v[a * b:a * b + b]))
                v = v[a * b + b:]
            assert len(v) == 0
            out.setdefault(ns, []).append(layers)
    return out


def sym_dens(z, logw=LOGW):
    """Information density (bits) of the true tone of each symbol from the outputs for its stored
    cells (true tone first); logw makes the stored wrong tones stand for all M - 1."""
    return (np.log(M) + z[:, 0] - logsumexp(z + logw, axis=1)) / np.log(2)


def fit(X, hidden, logw=LOGW, epochs=20, lr=3e-3, batch=1040, seed=0):
    """Adam on a ReLU MLP maximising the information density of the true tone (softmax over the
    tones of a symbol: rows of X come in groups of len(logw) cells, the true tone first).
    Returns [(W, c)] with the input standardisation folded in; the output offset is arbitrary."""
    rng = np.random.default_rng(seed)
    G = len(logw)
    mu, sd = X.mean(0), X.std(0)
    sizes = [X.shape[1], *hidden, 1]
    P = []
    for a, b in zip(sizes, sizes[1:]):
        P += [rng.normal(size=(b, a)) * np.sqrt(2 / a), np.zeros(b)]
    mom, var = [np.zeros_like(p) for p in P], [np.zeros_like(p) for p in P]
    nb = batch // G
    steps, t = epochs * (len(X) // G // nb), 0
    for _ in range(epochs):
        perm = rng.permutation(len(X) // G)
        for s in range(0, len(perm) - nb + 1, nb):
            h = [(X[(perm[s:s + nb, None] * G + np.arange(G)).ravel()] - mu) / sd]
            for l in range(0, len(P), 2):
                z = h[-1] @ P[l].T + P[l + 1]
                h.append(np.maximum(z, 0) if l < len(P) - 2 else z)
            g = softmax(h[-1].reshape(nb, G) + logw, axis=1)
            g[:, 0] -= 1
            g = g.reshape(-1, 1) / nb
            grads = [None] * len(P)
            for l in range(len(P) - 2, -1, -2):
                grads[l], grads[l + 1] = g.T @ h[l // 2], g.sum(0)
                if l:
                    g = (g @ P[l]) * (h[l // 2] > 0)
            t += 1
            a = lr * 0.5 * (1 + np.cos(np.pi * t / steps)) * np.sqrt(1 - 0.999 ** t) / (1 - 0.9 ** t)
            for p, gr, m, v in zip(P, grads, mom, var):
                m += 0.1 * (gr - m)
                v += 0.001 * (gr * gr - v)
                p -= a * m / (np.sqrt(v) + 1e-8)
    W0 = P[0] / sd
    return [(W0, P[1] - W0 @ mu)] + [(P[l], P[l + 1]) for l in range(2, len(P), 2)]


def fit_net(X, hidden=HIDDEN):
    """Fit, then fix the output offset so that exp(ll) averages 1 over noise cells."""
    layers = fit(X, hidden)
    rng = np.random.default_rng(5)
    spec = spectrogram((rng.normal(size=3 * NPER) + 1j * rng.normal(size=3 * NPER)) / np.sqrt(2))
    ll = nn_ll(layers, spec, np.arange(0, len(spec), 8)[:, None], np.arange(spec.shape[1])[None, :])
    return layers[:-1] + [(layers[-1][0], layers[-1][1] - np.log(np.exp(ll).mean()))]


def hand_ll(P, model):
    """dub2_wave.tone_ll on stored 'gen' cells."""
    kind, g, p = model
    e = P.reshape(-1, len(DB)).astype(float)
    if kind == "awgn":
        a = 2 * np.sqrt(g * e[:, PAD])
        return np.log(i0e(a)) + a
    return sum(g * pl / (1 + g * pl) * e[:, PAD + o] for o, pl in zip((-PAD, 0, PAD), p))


def sim_frame(cd, rng, fspread, snr, sub=1):
    """One period drawn as dub2_wave.trial does, with the tones scrambled.  Returns message, data
    tones, samples and the true (fractional) time and frequency indices of the frame."""
    amp = np.sqrt(10 ** (snr / 10) * 2500 / FS)
    msg = rng.integers(0, M, K)
    f0 = rng.uniform(200, 2800 - sub * M * FS / NSPS)
    xdt = rng.uniform(-0.3, 2.8)
    tones = cd.encode(msg) ^ SCR
    x = amp * fade(transmit(frame_tones(tones), f0, sub, xdt), fspread, rng)
    x += (rng.normal(size=NPER) + 1j * rng.normal(size=NPER)) / np.sqrt(2)
    return msg, tones, x, (0.5 + xdt) * FS / HOP, f0 * PAD * NSPS / FS


def gen_trial(args):
    """Per data symbol, at the grid alignment nearest to the truth: the cells b-4..b+4 of the
    transmitted tone, of the NH strongest wrong tones (centre energy + 1/4 of the energy of the
    9 cells) and of NU random other wrong tones.  Returns energies (symbols, 1 + NH + NU, 9) and
    (frame symbols, spread, snr) per symbol.  Spread: 0 Hz for 30% of the frames, else uniform to
    3 Hz; SNR: within 2 dB of roughly the 50% decode threshold of the prototype."""
    seed, frames = args
    rng = np.random.default_rng([1, NS, seed])
    cd = Codec(M_BITS, N, K)
    P, Q = [], []
    for _ in range(frames):
        fs = 0.0 if rng.random() < 0.3 else rng.uniform(0, 3)
        snr = (-26.65 + 1.1 * fs if NS == 23 else -24.8) + rng.uniform(-2, 2)
        _, tones, x, jt, bt = sim_frame(cd, rng, fs, snr)
        spec = spectrogram(x)
        rows, b = int(round(jt)) + 8 * np.array(DATA_POS), int(round(bt))
        s = spec[rows[:, None, None], (b + PAD * np.arange(M)[:, None] + DB) % spec.shape[1]]
        s = s[:, :, PAD] + s.sum(2) / 4
        s[np.arange(N), tones] = -1
        order = np.argsort(-s, axis=1)[:, :M - 1]                  # wrong tones, strongest first
        t = np.concatenate([tones[:, None], order[:, :NH], rng.permuted(order[:, NH:], axis=1)[:, :NU]], axis=1)
        P.append(spec[rows[:, None, None], (b + PAD * t[:, :, None] + DB) % spec.shape[1]].astype(np.float32))
        Q.append((NS, fs, snr))
    return np.concatenate(P), np.repeat(Q, N, axis=0)


def load_data(paths, hold=0.1):
    """(P, q) for training and for the held-out tail of every file."""
    tr, va = [], []
    for p in paths:
        d = np.load(p)
        n = int(len(d["q"]) * (1 - hold))
        tr.append([d[k][:n] for k in "Pq"])
        va.append([d[k][n:] for k in "Pq"])
    return [np.concatenate(a) for a in zip(*tr)], [np.concatenate(a) for a in zip(*va)]


def subsets(q):
    """Row masks of the (frame variant, spread class) subsets, in the order of the networks."""
    return {(int(ns), cls): (q[:, 0] == ns) & (q[:, 1] >= lo) & (q[:, 1] < hi)
            for ns in np.unique(q[:, 0]) for cls, (lo, hi) in CLASSES.items()}


def proxy_trial(args):
    """Total information density of the true codeword at the grid alignment nearest to the truth,
    for each hand-made model and each network."""
    nets, fspread, snr, seed, frames = args
    rng = np.random.default_rng([2, NS, seed, int(round((snr + 100) * 100)), int(fspread * 100)])
    cd = Codec(M_BITS, N, K)
    out = []
    for _ in range(frames):
        _, tones, x, jt, bt = sim_frame(cd, rng, fspread, snr)
        spec = spectrogram(x)
        j, b = int(round(jt)), int(round(bt))
        d = [dens_at(tone_ll(spec, m), j, b, 1) for m in MODELS] + [nn_dens(n, spec, j, b, 1) for n in nets]
        out.append([x[np.arange(N), tones].sum() for x in d])
    return out


def proxy(nets, fspread, snr, frames, pool):
    r = np.concatenate(pool.map(proxy_trial, [(nets, fspread, snr, s, frames // NPROC) for s in range(NPROC)]))
    names = [f"{m[0]}{i}" for i, m in enumerate(MODELS)] + [f"nn {c}" for c in CLASSES]
    print(f"{NS} symbols, spread {fspread} Hz, snr {snr}: {len(r)} frames, perfect sync; "
          f"mean density of the true codeword, bits / frames above {TAU}:")
    for nm, cols in list(zip(names, range(len(names)))) + [(k, v) for k, v in sets(nets).items()]:
        b = r[:, cols].max(1) if isinstance(cols, list) else r[:, cols]
        print(f"  {nm:14s} {b.mean():7.2f} {(b > TAU).sum():4d}")
    return r


def sets(nets):
    """Model ladders compared; the networks are models NM, NM + 1, ..."""
    nn = list(range(NM, NM + len(nets)))
    return {f"{NM} models": list(range(NM)), f"{NM} models + nn": list(range(NM)) + nn, "nn only": nn,
            "model 0 + nn": [0] + nn}


def receive3(cd, x, sub, ncand, nets, ladders):
    """dub2_wave.receive with the networks as extra models and the tones descrambled; runs the
    decoding ladder once per list of models (decoder calls are shared).
    Returns ([message or None], candidates)."""
    spec = spectrogram(x)
    lls = [tone_ll(spec, m) for m in MODELS]
    cands = []
    for i in SYNC_MODELS:
        for c in candidates(sync_metric(lls[i], sub), ncand // len(SYNC_MODELS)):
            if all(abs(c[0] - c2[0]) > 4 or abs(c[1] - c2[1]) > 3 for c2 in cands):
                cands.append(c)
    dens, memo = {}, {}

    def dec(ci, mi, budget):
        if (ci, mi) not in dens:
            j, b = cands[ci]
            x = dens_at(lls[mi], j, b, sub) if mi < NM else nn_dens(nets[mi - NM], spec, j, b, sub)
            dens[ci, mi] = x[np.arange(N)[:, None], np.arange(M) ^ SCR[:, None]]
        if (ci, mi, budget) not in memo:
            memo[ci, mi, budget] = cd.decode(dens[ci, mi], TAU, budget)[0]
        return memo[ci, mi, budget]

    def ladder(use):
        for budget in (2e3, 1e5):
            for ci in range(len(cands)):
                for mi in use:
                    msg = dec(ci, mi, budget)
                    if msg is not None:
                        return msg
        return None

    return [ladder(u) for u in ladders], cands


def eval_trial(args):
    """Per frame: for each ladder 1 = correct decode, -1 = false decode, 0 = none; then sync found."""
    nets, fspread, snr, seed, frames = args
    rng = np.random.default_rng([5, NS, seed, int(round((snr + 100) * 100)), int(fspread * 100)])
    cd = Codec(M_BITS, N, K)
    out = []
    for _ in range(frames):
        msg, _, x, jt, bt = sim_frame(cd, rng, fspread, snr)
        res, cands = receive3(cd, x, 1, 10, nets, list(sets(nets).values()))
        out.append([0 if r is None else 1 if (r == msg).all() else -1 for r in res] +
                   [any(abs(j - jt) <= 1.5 and abs(b - bt) <= 1.5 for j, b in cands)])
    return out


def evaluate(nets, fspread, snr, frames, pool):
    t0 = time.time()
    r = np.concatenate(pool.map(eval_trial, [(nets, fspread, snr, s, frames // NPROC) for s in range(NPROC)]))
    n, ok, names = len(r), r[:, :-1] == 1, list(sets(nets))
    print(f"{NS} symbols, spread {fspread} Hz, snr {snr}: {n} frames, sync found {r[:, -1].sum()}, "
          f"{(time.time() - t0) * NPROC / n:.1f} s/frame")
    for i, nm in enumerate(names):
        print(f"  {nm:14s} decoded {ok[:, i].sum():4d} ({ok[:, i].mean():6.1%})  false {(r[:, i] == -1).sum()}")
    for i in range(1, len(names)):
        gain, loss = (ok[:, i] & ~ok[:, 0]).sum(), (ok[:, 0] & ~ok[:, i]).sum()
        p = binomtest(int(gain), int(gain + loss)).pvalue if gain + loss else 1.0
        print(f"  {names[i]} vs {names[0]}: +{gain} -{loss} frames, sign test p = {p:.4f}")
    return r


def noise_trial(args):
    """Noise-only periods through the full ladder; also the sum of exp(ll) of each network over
    a fixed lattice of cells, and the largest ll."""
    nets, seed, frames = args
    rng = np.random.default_rng([4, NS, seed])
    cd = Codec(M_BITS, N, K)
    false, s, mx = 0, np.zeros(len(nets)), -np.inf
    for _ in range(frames):
        x = (rng.normal(size=NPER) + 1j * rng.normal(size=NPER)) / np.sqrt(2)
        res, _ = receive3(cd, x, 1, 10, nets, [sets(nets)[f"{NM} models + nn"]])
        false += res[0] is not None
        spec = spectrogram(x)
        ll = [nn_ll(n, spec, 8 * np.arange(1, N + 1)[:, None], PAD * np.arange(M)[None, :]) for n in nets]
        s, mx = s + np.exp(ll).sum((1, 2)), max(mx, np.max(ll))
    return false, s, frames * N * M, mx


def demo():
    rng = np.random.default_rng(1)
    # the trainer recovers a known log-likelihood ratio (up to its offset): 16 tones with
    # exponential energies, mean 1 + g for the true one and 1 for the others -> ll = e g / (1 + g)
    g = 4.0
    e = rng.exponential(size=(5000, 16)) * np.r_[1 + g, np.ones(15)]
    lay = fit(e.reshape(-1, 1), (8,), np.zeros(16))
    assert np.abs(np.diff(forward(lay, np.linspace(0, 8, 5)[:, None])) / 2 - g / (1 + g)).max() < 0.1
    # the exported networks: text round trip, decode a signal on their own, reject noise, calibrated on noise
    nets = load()
    save(nets, WEIGHTS.with_suffix(".tmp"))
    nets2 = load(WEIGHTS.with_suffix(".tmp"))
    WEIGHTS.with_suffix(".tmp").unlink()
    cd = Codec(M_BITS, N, K)
    msg = rng.integers(0, M, K)
    x = 0.2 * transmit(frame_tones(cd.encode(msg) ^ SCR), 734.5, 1, 1.3)   # about -19 dB
    x += (rng.normal(size=NPER) + 1j * rng.normal(size=NPER)) / np.sqrt(2)
    out, _ = receive3(cd, x, 1, 6, nets2[NS], [sets(nets[NS])["nn only"]])
    assert out[0] is not None and (out[0] == msg).all()
    noise = (rng.normal(size=NPER) + 1j * rng.normal(size=NPER)) / np.sqrt(2)
    assert receive3(cd, noise, 1, 6, nets[NS], [sets(nets[NS])[f"{NM} models + nn"]])[0][0] is None
    spec = spectrogram(noise)
    for a, b in zip(nets[NS], nets2[NS]):
        ll = nn_ll(a, spec, np.arange(8, 200, 8)[:, None], np.arange(0, spec.shape[1], PAD)[None, :])
        assert np.allclose(ll, nn_ll(b, spec, np.arange(8, 200, 8)[:, None], np.arange(0, spec.shape[1], PAD)[None, :]),
                           atol=1e-4)
        assert 0.5 < np.exp(ll).mean() < 2, np.exp(ll).mean()
    print("self-check ok")


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "demo":
        demo()
    elif cmd == "gen":
        with Pool(NPROC) as p:
            r = p.map(gen_trial, [(s, 50) for s in range(int(sys.argv[2]) // 50)], chunksize=1)
        np.savez(sys.argv[3], P=np.concatenate([a for a, _ in r]), q=np.concatenate([a for _, a in r]))
    elif cmd == "train":
        (P, q), (Pv, qv) = load_data(sys.argv[2:])
        sub = subsets(q)
        with Pool(min(NPROC, len(sub))) as p:
            fitted = p.map(fit_net, [np.sqrt(P[m].reshape(-1, len(DB))) for m in sub.values()], chunksize=1)
        nets = {}
        for (ns, _), layers in zip(sub, fitted):
            nets.setdefault(ns, []).append(layers)
        save(nets, WEIGHTS)
        print(f"{len(P)} training symbols; held-out information density per symbol, bits (rows: frame symbols and "
              f"spread class; columns: {', '.join(m[0] + str(i) for i, m in enumerate(MODELS))}, nn " +
              ", nn ".join(CLASSES) + ")")
        for (ns, cls), m in subsets(qv).items():
            d = [sym_dens(hand_ll(Pv[m], mod).reshape(-1, len(LOGW))) for mod in MODELS] + \
                [sym_dens(forward(n, np.sqrt(Pv[m].astype(float)))) for n in nets[ns]]
            print(f"  {ns} {cls}: " + " ".join(f"{x.mean():6.3f}" for x in d))
    else:
        nargs = {"proxy": 5, "eval": 5, "noise": 3}[cmd]
        nets = load(*sys.argv[nargs:])[NS]
        with Pool(NPROC) as p:
            if cmd == "proxy":
                proxy(nets, float(sys.argv[2]), float(sys.argv[3]), int(sys.argv[4]), p)
            elif cmd == "eval":
                evaluate(nets, float(sys.argv[2]), float(sys.argv[3]), int(sys.argv[4]), p)
            else:
                r = p.map(noise_trial, [(nets, s, 10) for s in range(int(sys.argv[2]) // 10)], chunksize=1)
                print(f"{NS} symbols, noise only: {sum(a[0] for a in r)} false decodes in {10 * len(r)} frames, "
                      f"tau {TAU}; mean exp(ll) over {sum(a[2] for a in r)} noise cells " +
                      " ".join(f"{v:.3f}" for v in sum(a[1] for a in r) / sum(a[2] for a in r)) +
                      f" ({', '.join(CLASSES)}), largest ll {max(a[3] for a in r):.1f}")
