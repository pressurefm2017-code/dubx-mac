/* dubxgpu sync_maps against a CPU reference written as the Fortran is
   (frame_metric over the windows, then drift_map), bit for bit.
   usage: test_sync [nb0 nfr ndr seed] */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "dubxgpu.h"

static unsigned rs = 1;
static float frand (void) { rs = rs * 1103515245u + 12345u; return ((rs >> 8) & 0xffff) / 65536.0f; }

static int ioffs (int ksym, int id, int nsym) { return (int) lrintf (id * 2 * (float) (ksym - 1) / (float) (nsym - 1)); }

int main (int argc, char ** argv)
{
  int nb0 = argc > 1 ? atoi (argv[1]) : 5896, nfr = argc > 2 ? atoi (argv[2]) : 354;
  int ndr = argc > 3 ? atoi (argv[3]) : 80;
  rs = argc > 4 ? (unsigned) atoi (argv[4]) : 1;
  const int nsym = 32, stride = 8, nq = 64, NSTEP = 8, ndrfull = 17;
  const int ipil[3] = {1, 11, 21}, ptone[3] = {57, 853 % 64, 512 % 64};
  int nb = nb0 + stride * (nq - 1);
  int nj = nfr - NSTEP * (nsym - 1);
  int jn1 = 30 < nj / 3 ? 30 : nj / 3, jn2 = jn1 + 44 < nj - 1 ? jn1 + 44 : nj - 1;
  int idata[32], ndat = 0, npil = 3;
  for (int i = 1; i <= nsym; ++i) { int p = 0; for (int k = 0; k < 3; ++k) if (ipil[k] == i) p = 1; if (!p) idata[ndat++] = i; }

  float * logw = malloc (sizeof (float) * nb0 * nfr);
  float * cp = malloc (sizeof (float) * nb * nj * npil);
  for (size_t i = 0; i < (size_t) nb0 * nfr; ++i) logw[i] = logf (0.5f + 3 * frand ()) * 1.37f;
  for (size_t i = 0; i < (size_t) nb * nj * npil; ++i) cp[i] = 4 * frand () - 1;
  int nid = 2 * ndr + 1;
  int * dio = malloc (sizeof (int) * nid * ndat), * pio = malloc (sizeof (int) * nid * npil), drow[32];
  for (int id = -ndr; id <= ndr; ++id)
    {
      for (int k = 0; k < ndat; ++k) dio[(id + ndr) * ndat + k] = ioffs (idata[k], id, nsym);
      for (int k = 0; k < npil; ++k) pio[(id + ndr) * npil + k] = stride * ptone[k] + ioffs (ipil[k], id, nsym);
    }
  for (int k = 0; k < ndat; ++k) drow[k] = NSTEP * (idata[k] - 1);

  /* passes as the second stage records them, two window sets */
  int win[8] = {0, nb0 / 3, nb0 / 2, nb0 - 1, 100, 300, 0, 0};
  int * pass = malloc (sizeof (int) * 8 * 4000), np = 0;
#define P(i_, a, b_, c, w0, nw) do { int * e = pass + 8 * np++; e[0] = i_; e[1] = a; e[2] = b_; e[3] = c; e[4] = abs (i_) > ndrfull; e[5] = w0; e[6] = nw; e[7] = 0; } while (0)
  for (int set = 0; set < 2; ++set)
    for (int id = -ndr; id <= ndr; ++id)
      {
        int w0 = set ? 2 : 0, nw = set ? 1 : 2;
        if (abs (id) > ndrfull)
          {
            P (id, jn1 + jn1 % 2, jn2, 2, w0, nw);
            if (id % 2 == 0) { P (id, 0, jn1 - 1, 4, w0, nw); P (id, jn2 + 1 + (jn2 + 1) % 2, nj - 1, 4, w0, nw); }
          }
        else
          {
            if (!set) P (id, jn1, jn2, 1, w0, nw);
            P (id, 0, jn1 - 1, 2, w0, nw);
            P (id, jn2 + 1 + (jn2 + 1) % 2, nj - 1, 2, w0, nw);
          }
      }
  size_t cells = (size_t) nb0 * nj;
  float * mr = malloc (4 * cells), * mx = malloc (4 * cells), * gr = malloc (4 * cells), * gx = malloc (4 * cells);
  int * ir = malloc (4 * cells), * ix = malloc (4 * cells), * gir = malloc (4 * cells), * gix = malloc (4 * cells);
  for (size_t i = 0; i < cells; ++i) { mr[i] = mx[i] = -1e30f; ir[i] = ix[i] = 0; }
  memcpy (gr, mr, 4 * cells); memcpy (gx, mx, 4 * cells); memcpy (gir, ir, 4 * cells); memcpy (gix, ix, 4 * cells);

  /* CPU reference: frame_metric (m over windows, data then pilots, clipped), then drift_map */
  clock_t t0 = clock ();
  float * m = malloc (4 * cells);
  for (int p = 0; p < np; ++p)
    {
      int * e = pass + 8 * p, id = e[0];
      for (int j = e[1]; j <= e[2]; j += e[3])
        for (int w = e[5]; w < e[5] + e[6]; ++w)
          {
            int lo0 = win[2 * w], hi0 = win[2 * w + 1];
            for (int b = lo0; b <= hi0; ++b) m[(size_t) j * nb0 + b] = 0.0f;
            for (int k = 0; k < ndat; ++k)
              {
                int io = dio[(id + ndr) * ndat + k], lo = lo0 > -io ? lo0 : -io, hi = hi0 < nb0 - 1 - io ? hi0 : nb0 - 1 - io;
                for (int b = lo; b <= hi; ++b) m[(size_t) j * nb0 + b] += logw[(size_t) (j + drow[k]) * nb0 + b + io];
              }
            for (int k = 0; k < npil; ++k)
              {
                int i = pio[(id + ndr) * npil + k], lo = lo0 > -i ? lo0 : -i, hi = hi0 < nb - 1 - i ? hi0 : nb - 1 - i;
                for (int b = lo; b <= hi; ++b) m[(size_t) j * nb0 + b] += cp[((size_t) k * nj + j) * nb + b + i];
              }
            for (int b = lo0; b <= hi0; ++b)
              {
                size_t c = (size_t) j * nb0 + b;
                float v = m[c];
                if (id) v -= 2.5f;
                if (e[4]) { if (v > mx[c]) { mx[c] = v; ix[c] = id; } }
                else { if (v > mr[c]) { mr[c] = v; ir[c] = id; } }
              }
          }
    }
  double tcpu = (double) (clock () - t0) / CLOCKS_PER_SEC;
  if (!dubxgpu_available ()) { char er[600]; dubxgpu_last_error (er, sizeof er); printf ("no device: %s\n", er); return 2; }
  char nm[256]; dubxgpu_device_name (nm, sizeof nm);
  struct timespec a, b2;
  clock_gettime (CLOCK_MONOTONIC, &a);
  int rc = dubxgpu_sync_maps (nb0, nb, nfr, nj, ndr, ndat, npil, 2.5f, logw, cp, dio, pio, drow, np, pass, 3, win, gr, gir, gx, gix);
  clock_gettime (CLOCK_MONOTONIC, &b2);
  if (rc) { char er[600]; dubxgpu_last_error (er, sizeof er); printf ("sync_maps failed: %s\n", er); return 3; }
  size_t bad = 0, badx = 0, set = 0;
  for (size_t i = 0; i < cells; ++i)
    {
      if (memcmp (&gr[i], &mr[i], 4) || gir[i] != ir[i]) ++bad;
      if (memcmp (&gx[i], &mx[i], 4) || gix[i] != ix[i]) ++badx;
      if (mr[i] > -1e29f) ++set;
    }
  printf ("device %s: passes %d cells %zu set %zu differ %zu wide differ %zu  cpu(1 thread) %.3f s gpu %.3f s\n",
          nm, np, cells, set, bad, badx, tcpu, (b2.tv_sec - a.tv_sec) + 1e-9 * (b2.tv_nsec - a.tv_nsec));
  return bad || badx;
}
