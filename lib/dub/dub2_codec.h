#ifndef DUB2_CODEC_H
#define DUB2_CODEC_H

#define DUB2_MAXQ 4096      /* largest alphabet, 2^12 tones */
#define DUB2_MAXK 16        /* message symbols */
#define DUB2_MAXV 96        /* message + transmitted symbols */
#define DUB2_MAXT 8         /* tone candidates kept per symbol */

typedef struct {
  int m, q, K, N, V;
  int ex[4 * DUB2_MAXQ], lg[DUB2_MAXQ];
  int ld[DUB2_MAXV][DUB2_MAXV];
  int sys, spos[DUB2_MAXK];   /* systematic: message symbol i is transmitted symbol spos[i] */
} dub2_code;

#ifdef __cplusplus
extern "C" {
#endif

/* m bits per symbol (6..12), K message symbols, N transmitted symbols. NULL if unsupported. */
dub2_code *dub2_new(int m, int K, int N);
void dub2_free(dub2_code *c);

/* msg[K] (values 0..q-1) -> tones[N] */
void dub2_encode(const dub2_code *c, const int *msg, int *tones);

/* dens[N*q]: information density of every tone of every received symbol, bits.
 * ap_n[K] / ap_val[K*DUB2_MAXT]: a-priori candidate values per message symbol
 * (ap_n[i] = 0: unknown); both may be NULL.
 * Returns 1 and fills msg[K] if a codeword scores above tau within the budget
 * of trials.  metric = best score seen, trials = work done (either may be NULL). */
int dub2_decode(const dub2_code *c, const float *dens, const int *ap_n, const int *ap_val,
                float tau, long budget, int *msg, float *metric, long *trials);

#ifdef __cplusplus
}
#endif
#endif
