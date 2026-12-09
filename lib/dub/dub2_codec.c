/* DUB2 channel code: Reed-Solomon over GF(2^m) and a best-first information-set
 * soft decoder.
 *
 * Mother code: length V = K + N, locators alpha^0..alpha^(V-1).  Positions
 * 0..K-1 hold the message symbols and are never transmitted; positions K..V-1
 * are the N transmitted symbols (tone numbers).  Any K positions of a codeword
 * determine it, so the decoder picks K (position, tone) pairs it trusts most,
 * rebuilds the codeword by Lagrange interpolation and scores it.  Pairs are
 * tried in order of decreasing joint posterior probability.  A-priori knowledge
 * of message symbols enters as free pairs on positions 0..K-1.
 *
 * Systematic variant (c->sys, submode A): the message symbols are the transmitted symbols
 * spos[0..K-1] themselves (positions 0..K-1 of the mother code are not used), so a message
 * symbol known a priori is a known tone on the air - a reference for the search and the
 * alignment, as a pilot is.  The code is as strong (any K positions determine the word);
 * a known symbol is then not scored: it carries nothing the decoder does not have.
 *
 * The score is the information density  sum_k dens[k][c_k]  (bits) and a
 * codeword is accepted only above tau: P(false decode) <= 2^(bits unknown - tau).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <time.h>
#include "dub2_codec.h"

/* Wall-clock deadline for every decode in progress (0 = none): a search that is still running
 * then gives up, whatever is left of its budget.  Set by the receiver for each period. */
static volatile double deadline;
static double now(void)
{
  struct timespec ts;
  timespec_get(&ts, TIME_UTC);
  return ts.tv_sec + 1e-9 * ts.tv_nsec;
}
void dub2_set_deadline(const float *seconds) { deadline = *seconds > 0 ? now() + *seconds : 0; }

static int poly_for(int m)
{
  switch (m) {
  case 6: return 0x43;
  case 7: return 0x89;
  case 8: return 0x11D;
  case 9: return 0x211;
  case 10: return 0x409;
  case 11: return 0x805;
  case 12: return 0x1053;
  }
  return 0;
}

dub2_code *dub2_new(int m, int K, int N)
{
  int q = 1 << m, q1 = q - 1, V = K + N, i, j, v = 1;
  dub2_code *c;
  if (!poly_for(m) || K < 1 || K > DUB2_MAXK || V > DUB2_MAXV || V > q1) return NULL;
  c = calloc(1, sizeof *c);
  if (!c) return NULL;
  c->m = m; c->q = q; c->K = K; c->N = N; c->V = V;
  for (i = 0; i < q1; i++) {
    c->ex[i] = v;
    c->lg[v] = i;
    v <<= 1;
    if (v & q) v ^= poly_for(m);
  }
  for (i = q1; i < 4 * q1; i++) c->ex[i] = c->ex[i - q1];
  for (i = 0; i < V; i++)
    for (j = 0; j < V; j++)
      c->ld[i][j] = i == j ? 0 : c->lg[c->ex[i] ^ c->ex[j]];
  return c;
}

void dub2_free(dub2_code *c) { free(c); }

/* Interpolation through K points (pos[i], val[i]): fills w[i] so that the
 * symbol at any other position j is  XOR_i ex[w[i] + lnum(j) - ld[j][pos[i]]]
 * (terms with w[i] < 0 are zero). */
static void lagrange_setup(const dub2_code *c, const int *pos, const int *val, int *w)
{
  int K = c->K, q1 = c->q - 1, i, s;
  for (i = 0; i < K; i++) {
    int den = 0;
    if (!val[i]) { w[i] = -1; continue; }
    for (s = 0; s < K; s++) den += c->ld[pos[i]][pos[s]];
    w[i] = (c->lg[val[i]] + q1 - den % q1) % q1;
  }
}

static int lagrange_eval(const dub2_code *c, const int *pos, const int *w, int j)
{
  int K = c->K, q1 = c->q - 1, i, num = 0, x = 0;
  for (i = 0; i < K; i++) num += c->ld[j][pos[i]];
  num = num % q1 + q1;                        /* keeps the exponent below non-negative */
  for (i = 0; i < K; i++)
    if (w[i] >= 0) x ^= c->ex[w[i] + num - c->ld[j][pos[i]]];
  return x;
}

#define MPOS(c, i) ((c)->sys ? (c)->K + (c)->spos[i] : (i))   /* position of message symbol i */

void dub2_encode(const dub2_code *c, const int *msg, int *tones)
{
  int pos[DUB2_MAXK], w[DUB2_MAXK], i;
  for (i = 0; i < c->K; i++) pos[i] = MPOS(c, i);
  lagrange_setup(c, pos, msg, w);
  for (i = 0; i < c->N; i++) tones[i] = lagrange_eval(c, pos, w, c->K + i);
  for (i = 0; i < c->K && c->sys; i++) tones[c->spos[i]] = msg[i];
}

typedef struct {
  const dub2_code *c;
  const float *dens;                 /* N x q, bits */
  int np;                            /* positions taking part in the search */
  int pos[DUB2_MAXV], nc[DUB2_MAXV], ap[DUB2_MAXV];   /* ap: an a-priori message symbol, not a received one */
  int tone[DUB2_MAXV][DUB2_MAXT];
  float cost[DUB2_MAXV][DUB2_MAXT];  /* -ln posterior */
  float gain[DUB2_MAXV][DUB2_MAXT];  /* density the pair contributes (0 for a-priori pairs) */
  float pre[DUB2_MAXV + DUB2_MAXK + 2];   /* prefix sums of cost[.][0], padded with +inf */
  int nrx, rx[DUB2_MAXV];            /* received positions, most reliable first */
  float rxmax[DUB2_MAXV], rxmaxsum;
  float lo, hi, tau, best;
  long trials, budget;
  int spos[DUB2_MAXK], sval[DUB2_MAXK];
  float sgain;
  int found, pruned, msg[DUB2_MAXK];
  int all;                           /* do not stop at the first word above tau: the best of the budget */
  const int *ap_n, *ap_val;         /* a-priori candidates the result must agree with */
} search;

static void leaf(search *s)
{
  const dub2_code *c = s->c;
  int K = c->K, q = c->q, w[DUB2_MAXK], i, t, used[DUB2_MAXV] = {0};
  float ub = s->rxmaxsum, need = s->tau > s->best ? s->tau : s->best;
  s->trials++;
  if ((s->trials & 2047) == 0 && deadline > 0 && now() > deadline) s->trials = s->budget;
  for (i = 0; i < K; i++) used[s->spos[i]] = 1;
  for (t = 0; t < s->nrx; t++)
    if (used[s->rx[t]]) ub -= s->rxmax[t];
  ub += s->sgain;
  if (ub <= need) return;
  lagrange_setup(c, s->spos, s->sval, w);
  for (t = 0; t < s->nrx; t++) {
    int j = s->rx[t];
    if (used[j]) continue;
    ub += s->dens[(j - K) * q + lagrange_eval(c, s->spos, w, j)] - s->rxmax[t];
    if (ub <= need) return;
  }
  {
    int m[DUB2_MAXK], r;
    for (i = 0; i < K; i++) {
      for (t = 0; t < K && s->spos[t] != MPOS(c, i); t++) ;
      m[i] = t < K ? s->sval[t] : lagrange_eval(c, s->spos, w, MPOS(c, i));
      if (s->ap_n && s->ap_n[i] > 0) {     /* a codeword that contradicts the a-priori symbols is not a result */
        for (r = 0; r < s->ap_n[i] && r < DUB2_MAXT && s->ap_val[i * DUB2_MAXT + r] != m[i]; r++) ;
        if (r == s->ap_n[i] || r == DUB2_MAXT) return;
      }
    }
    s->best = ub;
    if (ub > s->tau) {
      s->found = 1;
      memcpy(s->msg, m, K * sizeof m[0]);
    }
  }
}

static void dfs(search *s, int i, int n, float cost)
{
  int K = s->c->K, r;
  if (n == K) {
    if (cost > s->lo) leaf(s);
    return;
  }
  if ((s->found && !s->all) || s->trials >= s->budget) return;
  if (cost + s->pre[i + K - n] - s->pre[i] > s->hi) {            /* also catches running out of positions */
    if (s->pre[i + K - n] < 1e29f) s->pruned = 1;
    return;
  }
  for (r = 0; r < s->nc[i]; r++) {
    float c2 = cost + s->cost[i][r];
    if (c2 + s->pre[i + K - n] - s->pre[i + 1] > s->hi) {
      if (s->pre[i + K - n] < 1e29f) s->pruned = 1;
      break;
    }
    s->spos[n] = s->pos[i];
    s->sval[n] = s->tone[i][r];
    s->sgain += s->gain[i][r];
    dfs(s, i + 1, n + 1, c2);
    s->sgain -= s->gain[i][r];
    if (s->found && !s->all) return;
  }
  dfs(s, i + 1, n, cost);
}

/* Information sets drawn at random, a position with the probability of its best tone, the
 * best tone of each.  The ordered search above trusts what the densities say of themselves;
 * those of a symbol read against a phase reference (fill_coh) call a wrong tone as certain
 * as a right one, the positions then all cost the same, and the search goes through the
 * sets in the order of the list: one wrong symbol among the first and it does not end.  Drawn
 * at random, a word with w wrong symbols of N is met once in C(N,K)/C(N-w,K) sets: 330 for
 * 8 of 29.  A-priori symbols are in every set. */
static void random_sets(search *s, long n)
{
  int K = s->c->K, i, k, j, k0;
  unsigned long long x = 0x9E3779B97F4A7C15ULL;
  float w[DUB2_MAXV], tot, r, a;
  if (s->np < K || (s->found && !s->all)) return;
  s->trials = 0; s->budget = n;
  while ((!s->found || s->all) && s->trials < s->budget) {
    tot = 0;
    s->sgain = 0;
    k0 = 0;
    for (i = 0; i < s->np; i++) {
      if (s->ap[i]) {                          /* an a-priori symbol: always in the set, one of its values */
        x = x * 6364136223846793005ULL + 1442695040888963407ULL;
        s->spos[k0] = s->pos[i]; s->sval[k0] = s->tone[i][(int)((x >> 40) % (unsigned)s->nc[i])];
        k0++; w[i] = 0;
      } else { w[i] = expf(-s->cost[i][0]) + 1e-6f; tot += w[i]; }
    }
    for (k = k0; k < K; k++) {
      x = x * 6364136223846793005ULL + 1442695040888963407ULL;
      r = (float)((x >> 40) * (1.0 / 16777216.0)) * tot;
      for (j = 0, a = 0; j < s->np; j++) {
        if (w[j] <= 0) continue;
        a += w[j];
        if (a >= r) break;
      }
      if (j >= s->np) for (j = s->np - 1; w[j] <= 0; j--) ;
      s->spos[k] = s->pos[j]; s->sval[k] = s->tone[j][0]; s->sgain += s->gain[j][0];
      tot -= w[j]; w[j] = 0;
    }
    leaf(s);
  }
}

static int decode_r(const dub2_code *c, const float *dens, const int *ap_n, const int *ap_val,
                    float tau, long budget, long nrand, int *msg, float *metric, long *trials);

int dub2_decode(const dub2_code *c, const float *dens, const int *ap_n, const int *ap_val,
                float tau, long budget, int *msg, float *metric, long *trials)
{
  return decode_r(c, dens, ap_n, ap_val, tau, budget, 0, msg, metric, trials);
}

/* Meet in the middle, for densities that are honest (submode A: a symbol read against a phase
 * that is not its own, or with no phase at all).  The right tone of a good symbol then has a
 * quarter or a half, not all, and the ordered search needs millions of trials for a word 20
 * bits above the threshold (30 s, -27.5 dB, the first callsign known: 3 000 000).  Here the
 * information set is the a-priori symbols and K - nap received ones in two halves; every other
 * symbol of the codeword is the sum of what the a-priori symbols, the first half and the
 * second half give it, so the halves (each symbol with the tones that hold MITM_MASS of its
 * probability, 4096 and 16384 combinations at most) are matched on MITM_C more symbols that
 * must have one of their MITM_LC best tones: a hash on 12 bits instead of 4096 x 16384 trials.
 * The right word is found if its tones are on those lists; rot chooses the symbols among the
 * best. */
#define MITM_HMAX 8
#define MITM_C 2
#define MITM_LC 4
#define MITM_NT 32
#define MITM_MASS 0.97f
static void mitm(search *s, unsigned rot)
{
  const dub2_code *c = s->c;
  static const int cap[2] = {4096, 16384};
  int K = c->K, q = c->q, q1 = q - 1;
  int ap[DUB2_MAXK], nap = 0, rx[DUB2_MAXV], nrx = 0, sel[DUB2_MAXV], pool, P[DUB2_MAXK], den[DUB2_MAXK];
  int tgt[DUB2_MAXV], nt = 0, e[MITM_NT][DUB2_MAXK], n[2][MITM_HMAX], hs[2][MITM_HMAX], nh[2], cnt[2], napc = 1, nfree;
  int i, j, k, h, t, r, ci, cb, ac, r0, r1, bi = -1, bb = -1, ba = -1, head[4096];
  unsigned char (*hv[2])[MITM_NT], off[MITM_NT], d[MITM_NT];
  const float *dn[MITM_NT];
  float *hg[2], rem[MITM_NT + 1], best = s->tau > s->best ? s->tau : s->best;
  int *next;
  unsigned long long x = 0x9E3779B97F4A7C15ULL * (rot + 1);

  if (c->m != 6) return;
  for (i = 0; i < s->np; i++) {
    if (s->ap[i]) { if (nap < DUB2_MAXK) ap[nap] = i; nap++; } else rx[nrx++] = i;
  }
  nfree = K - nap;
  nh[0] = nfree / 2; nh[1] = nfree - nh[0];
  if (nh[0] < 1 || nh[1] > MITM_HMAX || nrx < nfree + MITM_C || nrx - nfree > MITM_NT) return;
  pool = nrx < nfree + MITM_C + 4 ? nrx : nfree + MITM_C + 4;
  for (i = 0; i < nrx; i++) sel[i] = i;
  for (i = 0; i < pool - 1 && rot; i++) {      /* (rot 0: the best two are the checks, the next ones the set) */
    x = x * 6364136223846793005ULL + 1442695040888963407ULL;
    j = i + (int)((x >> 33) % (unsigned)(pool - i));
    t = sel[i]; sel[i] = sel[j]; sel[j] = t;
  }
  for (i = 0; i < nap; i++) { P[i] = s->pos[ap[i]]; napc *= s->nc[ap[i]]; }
  for (h = 0, k = 0; h < 2; h++)
    for (i = 0; i < nh[h]; i++, k++) {
      float m = 0;
      hs[h][i] = rx[sel[MITM_C + k]];
      P[nap + k] = s->pos[hs[h][i]];
      for (j = 0; j < s->nc[hs[h][i]] && m < MITM_MASS; j++) m += exp2f(s->gain[hs[h][i]][j]) / q;
      n[h][i] = j;
    }
  for (h = 0; h < 2; h++)
    for (;;) {                                 /* too many combinations: the longest list loses its last tone */
      for (cnt[h] = 1, j = 0, i = 0; i < nh[h]; i++) { cnt[h] *= n[h][i]; if (n[h][i] >= n[h][j]) j = i; }
      if (cnt[h] <= cap[h]) break;
      n[h][j]--;
    }
  for (i = 0; i < MITM_C; i++) tgt[nt++] = rx[sel[i]];
  for (i = MITM_C + nfree; i < nrx; i++) tgt[nt++] = rx[sel[i]];
  for (i = 0; i < K; i++)
    for (den[i] = 0, k = 0; k < K; k++) den[i] += c->ld[P[i]][P[k]];
  for (t = 0; t < nt; t++) {                   /* exponents of the Lagrange coefficients (lagrange_eval) */
    int pj = s->pos[tgt[t]], num = 0;
    for (k = 0; k < K; k++) num += c->ld[pj][P[k]];
    for (i = 0; i < K; i++) e[t][i] = ((q1 - den[i] % q1) % q1 + num % q1 + q1 - c->ld[pj][P[i]]) % q1;
    dn[t] = s->dens + (pj - K) * q;
  }
  for (rem[nt] = 0, t = nt - 1; t >= 0; t--) rem[t] = rem[t + 1] + s->gain[tgt[t]][0];
  hv[0] = malloc((size_t)(cnt[0] + cnt[1]) * (sizeof *hv[0] + sizeof(float)) + cnt[0] * sizeof(int));
  if (!hv[0]) return;
  hv[1] = hv[0] + cnt[0];
  hg[0] = (float *)(hv[1] + cnt[1]); hg[1] = hg[0] + cnt[0];
  next = (int *)(hg[1] + cnt[1]);
  for (h = 0; h < 2; h++) {                    /* the table of a half grows symbol by symbol */
    int size = 1;
    memset(hv[h][0], 0, sizeof hv[h][0]); hg[h][0] = 0;
    for (i = 0; i < nh[h]; i++) {
      int si = hs[h][i];
      for (r = n[h][i] - 1; r >= 0; r--) {
        int v = s->tone[si][r];
        for (t = 0; t < nt; t++) d[t] = v ? (unsigned char)c->ex[c->lg[v] + e[t][nap + h * nh[0] + i]] : 0;
        for (ci = 0; ci < size; ci++) {
          unsigned char *o = hv[h][ci + r * size];
          const unsigned char *b = hv[h][ci];
          for (t = 0; t < nt; t++) o[t] = b[t] ^ d[t];
          hg[h][ci + r * size] = hg[h][ci] + s->gain[si][r];
        }
      }
      size *= n[h][i];
    }
  }
  memset(head, 0xFF, sizeof head);
  for (ci = 0; ci < cnt[0]; ci++) {
    k = hv[0][ci][0] | hv[0][ci][1] << 6;
    next[ci] = head[k]; head[k] = ci;
  }
  for (ac = 0; ac < napc; ac++) {              /* the values of the a-priori symbols */
    memset(off, 0, sizeof off);
    for (j = ac, i = 0; i < nap; j /= s->nc[ap[i]], i++) {
      int v = s->tone[ap[i]][j % s->nc[ap[i]]];
      if (v) for (t = 0; t < nt; t++) off[t] ^= c->ex[c->lg[v] + e[t][i]];
    }
    for (cb = 0; cb < cnt[1]; cb++) {
      const unsigned char *vb = hv[1][cb];
      int kb = (off[0] ^ vb[0]) | (off[1] ^ vb[1]) << 6;
      for (t = MITM_C; t < nt; t++) d[t] = off[t] ^ vb[t];
      for (r0 = 0; r0 < s->nc[tgt[0]] && r0 < MITM_LC; r0++)
        for (r1 = 0; r1 < s->nc[tgt[1]] && r1 < MITM_LC; r1++) {
          float gc = hg[1][cb] + s->gain[tgt[0]][r0] + s->gain[tgt[1]][r1];
          if (gc + rem[MITM_C] + s->pre[0] <= best - 6.0f * nh[0]) continue;    /* (a half cannot give more than 6 bits a symbol) */
          for (ci = head[kb ^ (s->tone[tgt[0]][r0] | s->tone[tgt[1]][r1] << 6)]; ci >= 0; ci = next[ci]) {
            const unsigned char *va = hv[0][ci];
            float g = gc + hg[0][ci];
            for (t = MITM_C; t < nt && g + rem[t] > best; t++) g += dn[t][d[t] ^ va[t]];
            if (t == nt && g > best) { best = g; bi = ci; bb = cb; ba = ac; }
          }
        }
    }
  }
  free(hv[0]);
  if (bi < 0) return;
  for (j = ba, i = 0; i < nap; j /= s->nc[ap[i]], i++) { s->spos[i] = P[i]; s->sval[i] = s->tone[ap[i]][j % s->nc[ap[i]]]; }
  s->sgain = 0;
  for (h = 0; h < 2; h++)
    for (j = h ? bb : bi, i = 0; i < nh[h]; j /= n[h][i], i++) {
      int si = hs[h][i], kk = nap + h * nh[0] + i;
      s->spos[kk] = s->pos[si]; s->sval[kk] = s->tone[si][j % n[h][i]];
      s->sgain += s->gain[si][j % n[h][i]];
    }
  leaf(s);
}

static int decode_r(const dub2_code *c, const float *dens, const int *ap_n, const int *ap_val,
                    float tau, long budget, long nrand, int *msg, float *metric, long *trials)
{
  search tmp, s;                     /* on the stack: decodes run in parallel threads */
  int K = c->K, N = c->N, q = c->q, i, k, t, r, idx[DUB2_MAXV];
  const float LN2 = 0.6931472f;

  memset(&tmp, 0, sizeof tmp);
  tmp.c = c; tmp.dens = dens;
  for (i = 0; i < K; i++) {                    /* a-priori candidates for message symbols */
    int n = ap_n ? ap_n[i] : 0;
    if (n < 1) continue;
    if (n > DUB2_MAXT) n = DUB2_MAXT;
    tmp.pos[tmp.np] = MPOS(c, i); tmp.nc[tmp.np] = n; tmp.ap[tmp.np] = 1;
    for (r = 0; r < n; r++) {
      tmp.tone[tmp.np][r] = ap_val[i * DUB2_MAXT + r];
      tmp.cost[tmp.np][r] = logf((float)n);
    }
    tmp.np++;
  }
  for (k = 0; k < N; k++) {                    /* best tones of every received symbol */
    const float *d = dens + k * q;
    int p, n = 0;
    for (i = 0; i < K && c->sys; i++)          /* known a priori: not a received symbol */
      if (c->spos[i] == k && ap_n && ap_n[i] > 0) break;
    if (c->sys && i < K) continue;
    p = tmp.np++;
    tmp.pos[p] = K + k;
    for (t = 0; t < q; t++) {
      if (n == DUB2_MAXT && d[t] <= tmp.gain[p][n - 1]) continue;
      r = n < DUB2_MAXT ? n++ : n - 1;
      for (; r > 0 && tmp.gain[p][r - 1] < d[t]; r--) {
        tmp.gain[p][r] = tmp.gain[p][r - 1];
        tmp.tone[p][r] = tmp.tone[p][r - 1];
      }
      tmp.gain[p][r] = d[t];
      tmp.tone[p][r] = t;
    }
    tmp.nc[p] = n;
    for (r = 0; r < n; r++) tmp.cost[p][r] = (c->m - tmp.gain[p][r]) * LN2;
  }

  for (i = 0; i < tmp.np; i++) {               /* most trusted positions first (insertion sort) */
    for (k = i; k > 0 && tmp.cost[idx[k - 1]][0] > tmp.cost[i][0]; k--) idx[k] = idx[k - 1];
    idx[k] = i;
  }
  memset(&s, 0, sizeof s);
  s.c = c; s.dens = dens; s.np = tmp.np; s.tau = tau; s.budget = budget; s.best = -1e30f;
  s.ap_n = ap_n; s.ap_val = ap_val; s.all = nrand < 0;
  for (i = 0; i < tmp.np; i++) {
    int p = idx[i];
    s.pos[i] = tmp.pos[p]; s.nc[i] = tmp.nc[p]; s.ap[i] = tmp.ap[p];
    memcpy(s.tone[i], tmp.tone[p], sizeof s.tone[i]);
    memcpy(s.cost[i], tmp.cost[p], sizeof s.cost[i]);
    memcpy(s.gain[i], tmp.gain[p], sizeof s.gain[i]);
    s.pre[i + 1] = s.pre[i] + s.cost[i][0];
    if (!s.ap[i]) {
      s.rx[s.nrx] = s.pos[i];
      s.rxmax[s.nrx] = s.gain[i][0];
      s.rxmaxsum += s.gain[i][0];
      s.nrx++;
    }
  }
  for (i = tmp.np + 1; i < DUB2_MAXV + DUB2_MAXK + 2; i++) s.pre[i] = 1e30f;

  if (s.all) {                                 /* (the best word of the whole budget: with a-priori symbols) */
    static int nrot = -1, nrotb;               /* (choices of the symbols: with a-priori symbols, without) */
    if (nrot < 0) {
      const char *v = getenv("DUB2_MITMB");
      nrotb = v ? atoi(v) : 4;
      v = getenv("DUB2_MITM");
      nrot = v ? atoi(v) : 8;
    }
    for (r = 0; r < (s.nrx < s.np ? nrot : nrotb) && !s.found; r++) mitm(&s, (unsigned)r);
    if (s.found) {                             /* (it is the best of far more words than the searches below see) */
      if (metric) *metric = s.best;
      if (trials) *trials = s.trials;
      memcpy(msg, s.msg, K * sizeof msg[0]);
      return 1;
    }
  }
  if (s.np >= K) {
    s.lo = -1.0f;
    s.hi = s.pre[K] + 0.01f;
    for (s.pruned = 1; (!s.found || s.all) && s.trials < s.budget && s.pruned; ) {
      long before = s.trials;
      s.pruned = 0;                            /* nothing cut by cost = search space exhausted */
      dfs(&s, 0, 0, 0.0f);
      s.lo = s.hi;
      s.hi += s.trials - before > 16 ? 0.7f : 2.0f;   /* work roughly doubles per 0.7 nat */
    }
  }
  if (nrand < 0) nrand = -nrand;               /* (negative: the best word of the whole budget) */
  if (nrand > 1) random_sets(&s, nrand);
  if (metric) *metric = s.best;
  if (trials) *trials = s.trials;
  if (s.found) memcpy(msg, s.msg, K * sizeof msg[0]);
  return s.found;
}

/* Fortran entry points (lib/dub/dub2.f90): the DUB2 codes, 8 message symbols of
 * GF(1024) in 20 (frame variant 1) or 40 (variant 2) tones. */
/* Submode A: systematic, the symbols of the first callsign (message symbols 0..4) spread over the frame */
static dub2_code *sys_a(dub2_code *c)
{
  static const int sp[13] = {0, 7, 14, 21, 28, 3, 10, 17, 24, 5, 12, 19, 26};
  if (c) { c->sys = 1; memcpy(c->spos, sp, sizeof sp); }
  return c;
}

static dub2_code *the_code(int nvar)
{
  static dub2_code *c[7];            /* variants 3, 4: 10 message symbols of GF(256) in 25 or 50 tones */
  int i = nvar >= 1 && nvar <= 7 ? nvar - 1 : 0;
  if (!c[i])                         /* variant 5: 13 message symbols of GF(64) in 29 tones */
    c[i] = i >= 5 ? dub2_new(8, 10, i == 5 ? 18 : 14) : i == 4 ? sys_a(dub2_new(6, 13, 29)) : i >= 2 ? dub2_new(8, 10, i == 3 ? 50 : 25) : dub2_new(10, 8, i ? 40 : 20);
  return c[i];
}

void dub2_enc(const int *msg, int *tones, const int *nvar) { dub2_encode(the_code(*nvar), msg, tones); }

/* apn[8] / apval[8*DUB2_MAXT]: a-priori candidates per message symbol (apn[i] = 0: unknown) */
void dub2_dec(const float *dens, const int *nvar, const float *tau, const int *budget,
              const int *apn, const int *apval, int *msg, float *metric, int *ok)
{
  *ok = dub2_decode(the_code(*nvar), dens, apn, apval, *tau, *budget, msg, metric, NULL);
}

/* ... and with nrand information sets drawn at random after the ordered search */
void dub2_decr(const float *dens, const int *nvar, const float *tau, const int *budget, const int *nrand,
               const int *apn, const int *apval, int *msg, float *metric, int *ok)
{
  *ok = decode_r(the_code(*nvar), dens, apn, apval, *tau, *budget, *nrand, msg, metric, NULL);
}
