/* DUB3: the channel code of the 64-tone DUB frames (letters C and wider, lib/dub/dub_mw.f90).
 *
 * 13 message symbols of GF(64) (the 78 payload bits) -> 63 code symbols, one per data symbol
 * of the frame.  No check sum is carried: a decode is accepted by the information it holds
 * (see dub_mw.f90), so all 63 symbols work for the message.  (The frames up to dub25 used the
 * QRA(15,65) code of Q65: 13 message symbols plus a 12-bit CRC in 63 transmitted symbols.)
 *
 * Structure: irregular repeat-accumulate.  Message symbol i takes part in defdeg[i] of the 50
 * parity equations, each time multiplied by a non-zero constant of the field; equation j is
 *     p[j] = p[j-1] + sum of its weighted message symbols        (p[-1] = 0)
 * and the codeword is the 13 message symbols followed by p[0..49].  Which symbol enters which
 * equation and with which constant comes from the generator below (a fixed seed): equations
 * are filled evenly, no symbol twice in one equation, and of 4000 arrangements the one with
 * the fewest pairs of symbols that share two equations is kept.
 *
 * Symbol k goes out on tone  mul[k] * symbol ^ scr[k]  (product in GF(64)), so that a steady
 * carrier is not a codeword and a frame heard one tone off is not one either.
 *
 * Decoder: belief propagation over GF(64) in the probability domain; the sum of an equation is
 * a convolution over the additive group, done with the Walsh-Hadamard transform.  The result
 * is accepted only when every equation holds.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define D3_K 13
#define D3_M 50
#define D3_N 63
#define D3_Q 64
#define D3_MAXE 400          /* message-symbol edges */
#define D3_MAXA 12           /* message symbols in one equation */

typedef struct {
  int ex[2 * 63 + 2], lg[64];
  int deg[D3_K], ne;
  int esym[D3_MAXE], echk[D3_MAXE], ew[D3_MAXE];        /* edge -> symbol, equation, weight */
  int cn[D3_M], ce[D3_M][D3_MAXA];                      /* equation -> its edges */
  int scr[D3_N], mul[D3_N];
} d3code;

static unsigned d3_seed;
static unsigned d3_rand(void)
{
  d3_seed = d3_seed * 1664525u + 1013904223u;
  return d3_seed >> 8;
}

static int gmul(const d3code *c, int a, int b)
{
  return a && b ? c->ex[c->lg[a] + c->lg[b]] : 0;
}

static d3code *code;
void dub3_reset(void) { code = NULL; }     /* (tests: another DUB3_DEG / DUB3_SEED) */

static const d3code *d3_build(void)
{
  static d3code c;
  static const int defdeg[D3_K] = {7, 6, 5, 4, 4, 4, 4, 3, 3, 3, 3, 2, 2};
  int i, j, k, v, e, trial, best = 1 << 30;
  int slot[D3_MAXE], bestslot[D3_MAXE];
  const char *env;
  if (code) return code;
  v = 1;
  for (i = 0; i < 63; i++) {                  /* GF(64), x^6 + x + 1 */
    c.ex[i] = v;
    c.lg[v] = i;
    v <<= 1;
    if (v & 64) v ^= 0x43;
  }
  for (i = 63; i < 2 * 63 + 2; i++) c.ex[i] = c.ex[i - 63];
  memcpy(c.deg, defdeg, sizeof defdeg);
  env = getenv("DUB3_DEG");                   /* (tests) thirteen degrees, e.g. "12 12 9 ..." */
  if (env) {
    const char *p = env;
    for (i = 0; i < D3_K; i++) {
      char *q;
      long d = strtol(p, &q, 10);
      if (q == p) break;
      c.deg[i] = d < 2 ? 2 : d > D3_M ? D3_M : (int)d;
      p = q;
    }
  }
  c.ne = 0;
  for (i = 0; i < D3_K; i++)
    for (k = 0; k < c.deg[i]; k++) c.esym[c.ne++] = i;
  d3_seed = 9u;                               /* chosen among 360 graphs: sim/d3tune.c, d3real.sh */
  env = getenv("DUB3_SEED");
  if (env) d3_seed = (unsigned)strtoul(env, NULL, 10);
  for (trial = 0; trial < 4000 && best > 0; trial++) {
    int cnt[D3_K][D3_K], bad = 0, pairs = 0, in[D3_M][D3_K];
    for (e = 0; e < c.ne; e++) slot[e] = e % D3_M;       /* equations filled evenly */
    for (e = c.ne - 1; e > 0; e--) {
      j = (int)(d3_rand() % (unsigned)(e + 1));
      k = slot[e]; slot[e] = slot[j]; slot[j] = k;
    }
    memset(in, 0, sizeof in);
    memset(cnt, 0, sizeof cnt);
    for (e = 0; e < c.ne; e++) {
      if (in[slot[e]][c.esym[e]]) bad++;
      in[slot[e]][c.esym[e]] = 1;
    }
    if (bad) continue;
    for (j = 0; j < D3_M; j++)
      for (i = 0; i < D3_K; i++)
        for (k = i + 1; k < D3_K; k++)
          if (in[j][i] && in[j][k]) cnt[i][k]++;
    for (i = 0; i < D3_K; i++)
      for (k = i + 1; k < D3_K; k++)
        if (cnt[i][k] > 1) pairs += (cnt[i][k] - 1) * (cnt[i][k] - 1);
    if (pairs < best) {
      best = pairs;
      memcpy(bestslot, slot, sizeof slot);
    }
  }
  if (best == 1 << 30) {                      /* (cannot happen with the degrees above) */
    for (e = 0; e < c.ne; e++) bestslot[e] = (e * 7 + c.esym[e] * 11) % D3_M;
  }
  memset(c.cn, 0, sizeof c.cn);
  for (e = 0; e < c.ne; e++) {
    c.echk[e] = bestslot[e];
    c.ew[e] = c.ex[d3_rand() % 63u];
    if (c.cn[c.echk[e]] < D3_MAXA) c.ce[c.echk[e]][c.cn[c.echk[e]]++] = e;
  }
  for (k = 0; k < D3_N; k++) {
    c.scr[k] = (int)(d3_rand() & 63u);
    c.mul[k] = c.ex[d3_rand() % 63u];
  }
  code = &c;
  return code;
}

static const d3code *d3(void)
{
  if (code) return code;
#pragma omp critical(dub3_init)
  d3_build();                                 /* (the tables: once, whoever asks first) */
  return code;
}

/* x[13] message symbols -> y[63] tones */
void dub3_enc(const int *x, int *y)
{
  const d3code *c = d3();
  int s[D3_N], j, t, p = 0;
  for (j = 0; j < D3_K; j++) s[j] = x[j] & 63;
  for (j = 0; j < D3_M; j++) {
    for (t = 0; t < c->cn[j]; t++) {
      int e = c->ce[j][t];
      p ^= gmul(c, c->ew[e], s[c->esym[e]]);
    }
    s[D3_K + j] = p;
  }
  for (j = 0; j < D3_N; j++) y[j] = gmul(c, c->mul[j], s[j]) ^ c->scr[j];
  {                                           /* (tests) the tones sent, for sim/d3tune.c */
    const char *e = getenv("DUB3_TRUEOUT");
    FILE *f = e ? fopen(e, "w") : NULL;
    if (f) { for (j = 0; j < D3_N; j++) fprintf(f, "%d ", y[j]); fclose(f); }
  }
}

/* tones of a codeword -> its 13 message symbols */
void dub3_msg(const int *y, int *x)
{
  const d3code *c = d3();
  int k, v;
  for (k = 0; k < D3_K; k++) {
    v = (y[k] ^ c->scr[k]) & 63;
    x[k] = v ? c->ex[c->lg[v] + 63 - c->lg[c->mul[k]]] : 0;
  }
}

static void wht(float *a)
{
  int h, i, j;
  for (h = 1; h < D3_Q; h <<= 1)
    for (i = 0; i < D3_Q; i += h << 1)
      for (j = i; j < i + h; j++) {
        float u = a[j], v = a[j + h];
        a[j] = u + v;
        a[j + h] = u - v;
      }
}

static void norm(float *a)
{
  float s = 0;
  int i;
  for (i = 0; i < D3_Q; i++) {
    if (!(a[i] > 1e-30f)) a[i] = 1e-30f;
    s += a[i];
  }
  s = 1.0f / s;
  for (i = 0; i < D3_Q; i++) a[i] *= s;
}

/* Belief propagation on channel probabilities ch (code symbols).  Returns 1 with hard[63] a
 * codeword, or 0 after maxiter rounds; post[63][64] are the last posteriors either way. */
static int bp(const d3code *c, float ch[D3_N][D3_Q], int maxiter, int *hard,
              float post[D3_N][D3_Q], float (*v2c)[D3_Q], float (*c2v)[D3_Q])
{
  static const float tiny = 1e-30f;
  int ne = c->ne, it, j, k, v, e, t;
  for (e = 0; e < ne; e++) memcpy(v2c[e], ch[c->esym[e]], sizeof ch[0]);
  for (j = 0; j < D3_M; j++) {
    if (j > 0) memcpy(v2c[ne + 2 * j], ch[D3_K + j - 1], sizeof ch[0]);
    memcpy(v2c[ne + 2 * j + 1], ch[D3_K + j], sizeof ch[0]);
  }
  for (it = 0; it < maxiter; it++) {
    for (j = 0; j < D3_M; j++) {             /* equations */
      float f[D3_MAXA + 2][D3_Q], pre[D3_MAXA + 3][D3_Q], suf[D3_Q], out[D3_Q];
      int idx[D3_MAXA + 2], n = 0, a;
      for (t = 0; t < c->cn[j]; t++) {       /* the weighted symbol: a permutation of the values */
        e = c->ce[j][t];
        for (v = 0; v < D3_Q; v++) f[n][gmul(c, c->ew[e], v)] = v2c[e][v];
        idx[n++] = e;
      }
      if (j > 0) { memcpy(f[n], v2c[ne + 2 * j], sizeof f[0]); idx[n++] = ne + 2 * j; }
      memcpy(f[n], v2c[ne + 2 * j + 1], sizeof f[0]); idx[n++] = ne + 2 * j + 1;
      for (a = 0; a < n; a++) wht(f[a]);
      for (v = 0; v < D3_Q; v++) pre[0][v] = 1.0f;
      for (a = 0; a < n; a++)
        for (v = 0; v < D3_Q; v++) pre[a + 1][v] = pre[a][v] * f[a][v];
      for (v = 0; v < D3_Q; v++) suf[v] = 1.0f;
      for (a = n - 1; a >= 0; a--) {
        for (v = 0; v < D3_Q; v++) out[v] = pre[a][v] * suf[v];
        for (v = 0; v < D3_Q; v++) suf[v] *= f[a][v];
        wht(out);
        norm(out);
        e = idx[a];
        if (e < ne) {
          for (v = 0; v < D3_Q; v++) c2v[e][v] = out[gmul(c, c->ew[e], v)];
        } else memcpy(c2v[e], out, sizeof out);
      }
    }
    memcpy(post, ch, sizeof ch[0] * D3_N);   /* symbols: posteriors, decisions, new messages */
    for (e = 0; e < ne; e++) {
      float *p = post[c->esym[e]];
      for (v = 0; v < D3_Q; v++) p[v] *= c2v[e][v] + tiny;
      norm(p);
    }
    for (j = 0; j < D3_M; j++) {
      float *p = post[D3_K + j];
      for (v = 0; v < D3_Q; v++) p[v] *= c2v[ne + 2 * j + 1][v] + tiny;
      if (j + 1 < D3_M)
        for (v = 0; v < D3_Q; v++) p[v] *= c2v[ne + 2 * (j + 1)][v] + tiny;
      norm(p);
    }
    for (k = 0; k < D3_N; k++) {
      hard[k] = 0;
      for (v = 1; v < D3_Q; v++) if (post[k][v] > post[k][hard[k]]) hard[k] = v;
    }
    {
      int p = 0, good = 1;
      for (j = 0; j < D3_M && good; j++) {
        for (t = 0; t < c->cn[j]; t++) {
          e = c->ce[j][t];
          p ^= gmul(c, c->ew[e], hard[c->esym[e]]);
        }
        if (p != hard[D3_K + j]) good = 0;
      }
      if (good) return 1;
    }
    for (e = 0; e < ne; e++) {                /* everything but the edge's own message */
      float *p = post[c->esym[e]];
      for (v = 0; v < D3_Q; v++) v2c[e][v] = p[v] / (c2v[e][v] + tiny);
      norm(v2c[e]);
    }
    for (j = 0; j < D3_M; j++) {
      float *p = post[D3_K + j];
      for (v = 0; v < D3_Q; v++) v2c[ne + 2 * j + 1][v] = p[v] / (c2v[ne + 2 * j + 1][v] + tiny);
      norm(v2c[ne + 2 * j + 1]);
      if (j + 1 < D3_M) {
        for (v = 0; v < D3_Q; v++) v2c[ne + 2 * (j + 1)][v] = p[v] / (c2v[ne + 2 * (j + 1)][v] + tiny);
        norm(v2c[ne + 2 * (j + 1)]);
      }
    }
  }
  return 0;
}

static float score(float ch[D3_N][D3_Q], const int *hard)
{
  float s = 0;
  int k;
  for (k = 0; k < D3_N; k++) s += logf(ch[k][hard[k]] > 1e-30f ? ch[k][hard[k]] : 1e-30f);
  return s;
}

/* The message symbol whose posterior is the least decided (not in skip), or -1. */
static int least_certain(float post[D3_N][D3_Q], const int *skip)
{
  int k, v, best = -1;
  float bh = 0.05f;                           /* a symbol that is decided is not worth pinning */
  for (k = 0; k < D3_K; k++) {
    float h = 0;
    if (skip[k]) continue;
    for (v = 0; v < D3_Q; v++) if (post[k][v] > 1e-12f) h -= post[k][v] * logf(post[k][v]);
    if (h > bh) { bh = h; best = k; }
  }
  return best;
}

static void top_values(const float *p, int n, int *val)
{
  int i, v, k;
  for (i = 0; i < n; i++) {
    val[i] = -1;
    for (v = 0; v < D3_Q; v++) {
      for (k = 0; k < i && val[k] != v; k++) ;
      if (k < i) continue;
      if (val[i] < 0 || p[v] > p[val[i]]) val[i] = v;
    }
  }
}

/* prob[63][64]: probability of every tone of every data symbol (Fortran prob(64,63)).
 * mask/sym[13]: bits of the message symbols known beforehand.
 * ok = 1 and x[13] filled when the decoder settles on a codeword.
 *
 * Second stage, when belief propagation does not settle: the least certain message symbol is
 * pinned to each of its D3_G1 likeliest values in turn (and under each, the next least certain
 * one to D3_G2 values) and the propagation repeated; of the codewords this finds, the one the
 * channel makes likeliest is the result.  A symbol known for certain is what an a-priori
 * callsign gives the decoder; here the decoder supplies it by trial. */
/* When the first propagation does not settle it is run again with D3_FLOOR of every symbol's
 * probability spread over all 64 values.  With another station on the frequency the strongest
 * tone of a symbol is often not ours, and a symbol that excludes the right value outright
 * cannot be outvoted by the equations.  Measured (60C, spread 10 Hz, five stations within
 * 40 Hz, no frame network): 2 of 50 without the second look, 47 of 50 with it; applied from
 * the start it would cost a station alone at the threshold 17 decodes in 115. */
#define D3_FLOOR 0.3f
#define D3_G1 4
#define D3_G2 3
void dub3_dec(const float *prob, const int *mask, const int *sym, const int *maxiter,
              int *x, int *ok)
{
  const d3code *c = d3();
  float ch[D3_N][D3_Q], ch1[D3_N][D3_Q], ch2[D3_N][D3_Q];
  float post[D3_N][D3_Q], post1[D3_N][D3_Q], post2[D3_N][D3_Q];
  float (*v2c)[D3_Q], (*c2v)[D3_Q], best = -1e30f, sc;
  int hard[D3_N], skip[D3_K] = {0}, v1[D3_G1], v2[D3_G2];
  int k, v, i1, i2, a, b, g1 = D3_G1, g2 = D3_G2, it2;
  static int stage2 = -1;
  static float flo = -1;
  if (flo < 0) {
    const char *e = getenv("DUB3_FLOOR");    /* (tests) */
    flo = e ? (float)atof(e) : D3_FLOOR;
  }
  if (stage2 < 0) {
    const char *e = getenv("DUB3_STAGE2");   /* (tests) 0: belief propagation alone */
    stage2 = e ? atoi(e) : 0;            /* measured: nothing gained for three times the time */
  }
  *ok = 0;
  {                                           /* (tests) every call's probabilities, for sim/d3tune.c */
    const char *e = getenv("DUB3_DUMP");
    FILE *f = e ? fopen(e, "ab") : NULL;
    if (f) { fwrite(prob, sizeof(float), D3_N * D3_Q, f); fclose(f); }
  }
  v2c = malloc((size_t)(c->ne + 2 * D3_M) * sizeof *v2c);
  c2v = malloc((size_t)(c->ne + 2 * D3_M) * sizeof *c2v);
  if (!v2c || !c2v) { free(v2c); free(c2v); return; }
  for (k = 0; k < D3_N; k++) {
    for (v = 0; v < D3_Q; v++) {
      float p = prob[k * D3_Q + (gmul(c, c->mul[k], v) ^ c->scr[k])];
      if (k < D3_K && ((v ^ sym[k]) & mask[k] & 63)) p = 0;
      ch[k][v] = p;
    }
    norm(ch[k]);
  }
  if (bp(c, ch, *maxiter, hard, post, v2c, c2v)) {
    for (k = 0; k < D3_K; k++) x[k] = hard[k];
    *ok = 1;
  } else if (flo > 0) {                       /* second look: see D3_FLOOR */
    for (k = 0; k < D3_N; k++)
      for (v = 0; v < D3_Q; v++)
        if (!(k < D3_K && ((v ^ sym[k]) & mask[k] & 63))) ch1[k][v] = (1.0f - flo) * ch[k][v] + flo / D3_Q;
        else ch1[k][v] = 0;
    if (bp(c, ch1, *maxiter, hard, post1, v2c, c2v)) {
      for (k = 0; k < D3_K; k++) x[k] = hard[k];
      *ok = 1;
    }
  }
  if (*ok) {
  } else if (stage2 > 0 && (i1 = least_certain(post, skip)) >= 0) {
    it2 = *maxiter < 40 ? *maxiter : 40;
    top_values(post[i1], g1, v1);
    skip[i1] = 1;
    for (a = 0; a < g1; a++) {
      memcpy(ch1, ch, sizeof ch);
      for (v = 0; v < D3_Q; v++) ch1[i1][v] = v == v1[a] ? 1.0f : 0.0f;
      if (bp(c, ch1, it2, hard, post1, v2c, c2v)) {
        sc = score(ch, hard);
        if (sc > best) { best = sc; for (k = 0; k < D3_K; k++) x[k] = hard[k]; *ok = 1; }
        continue;
      }
      if (stage2 < 2 || (i2 = least_certain(post1, skip)) < 0) continue;
      top_values(post1[i2], g2, v2);
      for (b = 0; b < g2; b++) {
        memcpy(ch2, ch1, sizeof ch);
        for (v = 0; v < D3_Q; v++) ch2[i2][v] = v == v2[b] ? 1.0f : 0.0f;
        if (bp(c, ch2, it2, hard, post2, v2c, c2v)) {
          sc = score(ch, hard);
          if (sc > best) { best = sc; for (k = 0; k < D3_K; k++) x[k] = hard[k]; *ok = 1; }
        }
      }
    }
  }
  free(v2c);
  free(c2v);
}
