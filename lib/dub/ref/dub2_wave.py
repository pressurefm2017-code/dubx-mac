"""DUB2 waveform-level prototype: transmit signal, EME fading, blind search over the
whole passband, decode.  This is the receiver the engine implements, in numpy,
on the frame the engine sends (lib/dub/dub2.f90: pilots, tone scrambling); the
engine has since gained more (drift search, carrier blanking, averaging, lists).

usage: python dub2_wave.py demo
       python dub2_wave.py sim SUB FSPREAD snr_from snr_to step frames [ncand [g0]]
         SUB = tone spacing multiplier (1 = A, 2 = B), FSPREAD = Doppler spread, Hz
         (same truncated-Lorentzian fading model as q65sim/dubsim)
"""
import os
import sys
import time
from multiprocessing import Pool

import numpy as np
from scipy.special import i0e

from dub2 import Codec, density

M_BITS, N, K = 10, 20, 8
M = 1 << M_BITS
NS = 23                              # symbols per frame
PIL_POS = [0, 10, 20]                # pilot symbols (0-based) ...
PIL_TONE = [57, 853, 512]            # ... and their tones
FS = 3000                            # complex sample rate of the model, Hz
NSPS = 3360                          # samples per symbol (13440 at 12 kHz): 1.12 s, 0.893 Hz
if os.environ.get("DUB2_VARIANT") == "B":   # research variant: twice as many symbols of half the length
    N, NS, NSPS = 40, 46, 1680
    PIL_POS = [0, 10, 19, 27, 36, 43]
    PIL_TONE = [57, 853, 512, 60, 700, 300]
DATA_POS = [k for k in range(NS) if k not in PIL_POS]
HOP = NSPS // 8
PAD = 4                              # frequency oversampling of the spectrogram
NPER = 30 * FS
TAU = K * M_BITS + 13 + 5            # +5 bits: several sync candidates and channel models are tried per period

# Data symbol k goes out on tone gfmul(code symbol, SMUL[k]) ^ SCRAMBLE[k] (product in
# GF(1024), polynomial x^10 + x^3 + 1): see lib/dub/dub2.f90 for why both are needed.
SCRAMBLE = [309, 26, 488, 720, 785, 736, 677, 849, 620, 166, 361, 182, 715, 719, 799, 820, 464, 644, 197, 941,
            972, 759, 1017, 98, 900, 48, 246, 529, 699, 192, 154, 81, 557, 940, 507, 163, 892, 526, 845, 798]
SMUL = [217, 970, 221, 652, 416, 879, 954, 347, 518, 664, 331, 590, 15, 520, 195, 706, 8, 780, 535, 516,
        645, 1017, 374, 963, 252, 579, 449, 576, 367, 573, 265, 854, 897, 725, 39, 231, 588, 447, 414, 470]


def gfmul(a, b):
    r = 0
    while b:
        if b & 1:
            r ^= a
        b >>= 1
        a <<= 1
        if a & 1024:
            a ^= 1033
    return r


TMAP = np.array([[gfmul(c, SMUL[k]) ^ SCRAMBLE[k] for c in range(M)] for k in range(N)])   # tone of a code symbol
IMAP = np.argsort(TMAP, axis=1)                                                           # ... and back


def frame_tones(code):
    """Tones of a frame from its N code symbols."""
    t = np.zeros(NS, dtype=int)
    t[PIL_POS] = PIL_TONE
    t[DATA_POS] = TMAP[np.arange(N), code]
    return t


def transmit(tones, f0, sub, xdt):
    """Unit-amplitude continuous-phase FSK starting 0.5 s + xdt into the period."""
    f = f0 + sub * np.repeat(tones, NSPS) * FS / NSPS
    x = np.zeros(NPER, dtype=complex)
    n0 = int(round((0.5 + xdt) * FS))
    x[n0:n0 + NS * NSPS] = np.exp(2j * np.pi * np.cumsum(f) / FS)
    return x


def fade(x, fspread, rng):
    """Rayleigh fading with q65sim's truncated Lorentzian Doppler spectrum."""
    if fspread == 0:
        return x
    n = len(x)
    f = np.fft.fftfreq(n, 1 / FS)
    xx = 6.0 * np.abs(f) / fspread
    a = np.where(xx < 3.0, np.sqrt(np.maximum(1.111 / (1 + xx * xx) - 0.1, 0)), 0.0)
    z = a * (rng.normal(size=n) + 1j * rng.normal(size=n))
    c = np.fft.ifft(z)
    return x * c / np.sqrt(np.mean(np.abs(c) ** 2))


def spectrogram(x):
    """Energies (time step HOP, frequency step 1/(PAD*Ts)); white noise of unit variance gives mean 1."""
    j = (len(x) - NSPS) // HOP + 1
    idx = np.arange(NSPS)[None, :] + HOP * np.arange(j)[:, None]
    return np.abs(np.fft.fft(x[idx], n=PAD * NSPS, axis=1)) ** 2 / NSPS


# Channel models tried by the receiver: steady signal, then Rayleigh fading with the
# symbol energy split over the bins at -1/Ts, 0, +1/Ts in the given proportions.
MODELS = [("awgn", 7.0, None), ("fade", 9.0, (0.0, 1.0, 0.0)),
          ("fade", 10.0, (0.15, 0.7, 0.15)), ("fade", 11.0, (0.25, 0.5, 0.25))]
SYNC_MODELS = [0, 2]                 # models used to build the candidate list


def tone_ll(spec, model):
    """Log-likelihood ratio 'a tone is centred on this cell' vs noise, for every cell."""
    kind, g, p = model
    if kind == "awgn":
        a = 2 * np.sqrt(g * spec)
        return np.log(i0e(a)) + a
    ll = np.zeros_like(spec)
    for off, pl in zip((-PAD, 0, PAD), p):
        if pl > 0:
            c = g * pl / (1 + g * pl)
            if off == 0:
                ll += c * spec
            elif off > 0:
                ll[:, :-off] += c * spec[:, off:]
            else:
                ll[:, -off:] += c * spec[:, :off]
    return ll


def sync_metric(ll, sub):
    """Log-likelihood ratio 'DUB2 frame starts at time j, lowest tone at bin b' vs noise,
    with unknown data: pilots contribute their own cell, data symbols the average
    likelihood over the M tones."""
    stride = PAD * sub
    nb0 = ll.shape[1] - stride * (M - 1)
    j0 = ll.shape[0] - 8 * (NS - 1)
    e = np.exp(np.minimum(ll, 25.0))       # clipped: a strong signal must not swamp the running sums
    logw = np.empty((ll.shape[0], nb0))
    for r in range(stride):
        c = np.cumsum(e[:, r::stride], axis=1)
        c = np.concatenate([np.zeros((len(c), 1)), c], axis=1)
        win = c[:, M:] - c[:, :-M]
        k = len(range(r, nb0, stride))
        logw[:, r:nb0:stride] = np.log(np.maximum(win[:, :k], 1e-3) / M)
    met = np.zeros((j0, nb0))
    for k in DATA_POS:
        met += logw[8 * k:8 * k + j0]
    for p, t in zip(PIL_POS, PIL_TONE):
        met += ll[8 * p:8 * p + j0, stride * t:stride * t + nb0]
    return met


def candidates(met, ncand):
    """Strongest peaks, at most one per neighbourhood."""
    order = np.argsort(-met, axis=None)[:50 * ncand]
    out = []
    for o in order:
        j, b = divmod(int(o), met.shape[1])
        if all(abs(j - j2) > 4 or abs(b - b2) > 3 for j2, b2 in out):
            out.append((j, b))
            if len(out) == ncand:
                break
    return out


def dens_at(ll, j, b, sub):
    """Information density (bits) of every code symbol of the data symbols of a candidate."""
    x = ll[j + 8 * np.array(DATA_POS)][:, b + PAD * sub * np.arange(M)]
    x = x[np.arange(N)[:, None], TMAP]             # by tone -> by code symbol
    mx = x.max(1, keepdims=True)
    return (x - mx - np.log(np.exp(x - mx).mean(1, keepdims=True))) / np.log(2)


def receive(cd, x, sub, ncand, models=None):
    """Returns (message or None, list of candidates)."""
    spec = spectrogram(x)
    lls = [tone_ll(spec, m) for m in MODELS]
    cands = []
    for i in SYNC_MODELS:
        for c in candidates(sync_metric(lls[i], sub), ncand // len(SYNC_MODELS)):
            if all(abs(c[0] - c2[0]) > 4 or abs(c[1] - c2[1]) > 3 for c2 in cands):
                cands.append(c)
    use = range(len(MODELS)) if models is None else models
    dens = [dens_at(lls[i], j, b, sub) for j, b in cands for i in use]
    for budget in (2e3, 1e5):                      # cheap pass over all candidates first
        for d in dens:
            msg, _, _ = cd.decode(d, TAU, budget)
            if msg is not None:
                return msg, cands
    return None, cands


def trial(args):
    sub, fspread, snr, seed, frames, ncand, g0 = args
    rng = np.random.default_rng(seed)
    cd = Codec(M_BITS, N, K)
    amp = np.sqrt(10 ** (snr / 10) * 2500 / FS)
    ok = bad = synced = 0
    for _ in range(frames):
        msg = rng.integers(0, M, K)
        f0 = rng.uniform(200, 2800 - sub * M * FS / NSPS)
        xdt = rng.uniform(-0.3, 2.8)
        x = amp * fade(transmit(frame_tones(cd.encode(msg)), f0, sub, xdt), fspread, rng)
        x += (rng.normal(size=NPER) + 1j * rng.normal(size=NPER)) / np.sqrt(2)
        out, cands = receive(cd, x, sub, ncand)
        jt, bt = (0.5 + xdt) * FS / HOP, f0 * PAD * NSPS / FS
        synced += any(abs(j - jt) <= 1.5 and abs(b - bt) <= 1.5 for j, b in cands)
        if out is not None:
            if (out == msg).all():
                ok += 1
            else:
                bad += 1
    return ok, bad, synced


def demo():
    rng = np.random.default_rng(1)
    cd = Codec(M_BITS, N, K)
    msg = rng.integers(0, M, K)
    f0 = 1234.5 if N == 20 else 634.5        # the wider variant has to stay below 2800 Hz
    x = 0.2 * transmit(frame_tones(cd.encode(msg)), f0, 1, 1.3)          # about -13 dB
    x += (rng.normal(size=NPER) + 1j * rng.normal(size=NPER)) / np.sqrt(2)
    out, cands = receive(cd, x, 1, 6)
    assert out is not None and (out == msg).all()
    noise = (rng.normal(size=NPER) + 1j * rng.normal(size=NPER)) / np.sqrt(2)
    assert receive(cd, noise, 1, 6)[0] is None
    # The frame is the engine's: the tones dubsim prints for "CQ EA8DUB IL18" in DUB-30A
    # must be the pilots plus the scrambled tones of a codeword.
    if N == 20:
        engine = np.array([57, 749, 819, 191, 311, 320, 460, 171, 171, 851, 853, 214, 896, 978, 839,
                           78, 553, 511, 188, 803, 512, 155, 882])
        assert list(engine[PIL_POS]) == PIL_TONE
        code = IMAP[np.arange(N), engine[DATA_POS]]
        d = np.full((N, M), -20.0)
        d[np.arange(N), code] = 10.0
        m, _, _ = cd.decode(d, TAU, 2e3)
        assert m is not None and (cd.encode(m) == code).all() and (frame_tones(code) == engine).all()
    print("self-check ok")


if __name__ == "__main__":
    if sys.argv[1] == "demo":
        demo()
    else:
        sub, fspread = int(sys.argv[2]), float(sys.argv[3])
        a, b, st = map(float, sys.argv[4:7])
        frames = int(sys.argv[7])
        ncand = int(sys.argv[8]) if len(sys.argv) > 8 else 10
        g0 = float(sys.argv[9]) if len(sys.argv) > 9 else 7.0
        print(f"DUB2-30 waveform model: {M}-FSK, {NS} symbols of {NSPS / FS:.2f} s, spacing "
              f"{sub * FS / NSPS:.3f} Hz, band {sub * M * FS / NSPS:.0f} Hz, spread {fspread} Hz, "
              f"{ncand} sync candidates, blind search 200-2800 Hz, tau {TAU}")
        with Pool(7) as p:
            for snr in np.arange(a, b + 1e-9, st):
                t0 = time.time()
                per = max(1, frames // 7)
                r = np.sum(p.map(trial, [(sub, fspread, snr, 100 * s + int(snr * 10) % 91, per, ncand, g0)
                                         for s in range(7)]), axis=0)
                n = per * 7
                print(f"  snr {snr:6.2f}  decoded {r[0] / n:6.1%}  false {r[1]}/{n}  "
                      f"sync found {r[2] / n:6.1%}  {(time.time() - t0) * 7 / n:5.1f} s/frame", flush=True)
