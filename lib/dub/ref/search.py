import os, sys
os.environ["OMP_NUM_THREADS"] = os.environ["OPENBLAS_NUM_THREADS"] = "2"
from multiprocessing import Pool
import dubcode as d
GUESS = eval(os.environ.get('GUESS', 'None'))        # (n_vars, n_vals) for guess decoding
TDATA = float(os.environ.get('TDATA', 22.2))   # seconds of data symbols in a DUB frame

def run(job):
    n, seed, snr, frames, fading = job
    c = d.load_q65_code() if n == 0 else d.make_dub_code(n_sent=n, seed=seed)
    ts = 0.3 if n == 0 else TDATA / n
    f, und, it = d.fer(c, snr, ts=ts, frames=frames, seed=1000 + seed, fading=fading, guess=GUESS)
    return n, seed, snr, f, und, it

if __name__ == "__main__":
    jobs = eval(sys.argv[1])
    with Pool(7) as p:
        for r in p.imap(run, jobs):
            print("n=%2d seed=%2d snr=%6.2f FER=%.3f undetected=%.4f iters=%.1f" % r, flush=True)
