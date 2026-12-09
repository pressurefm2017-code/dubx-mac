/* DUBX GPU kernels.  Plain IEEE single precision, no contraction, no relaxed
   math: the sums must come out exactly as the Fortran's. */
#pragma OPENCL FP_CONTRACT OFF

/* One work-item per cell (b, j) of the sync map; see dubxgpu.h. */
__kernel void sync_maps (const int nb0, const int nb, const int nj, const int ndr,
                         const int ndat, const int npil, const float drpen,
                         __global const float * restrict logw,
                         __global const float * restrict cp,
                         __global const int * restrict dio,
                         __global const int * restrict pio,
                         __global const int * restrict drow,
                         const int npass,
                         __global const int * restrict pass,
                         __global const int * restrict win,
                         __global float * metr, __global int * idr,
                         __global float * metx, __global int * idx,
                         const int has_wide)
{
  const int b = get_global_id (0);
  const int j = get_global_id (1);
  if (b >= nb0 || j >= nj) return;
  const size_t cell = (size_t) j * nb0 + b;
  float best = metr[cell];
  int bid = idr[cell];
  float bestx = 0.0f;
  int bidx = 0;
  if (has_wide) { bestx = metx[cell]; bidx = idx[cell]; }
  int touched = 0, touchedx = 0;
  for (int p = 0; p < npass; ++p)
    {
      __global const int * e = pass + 8 * p;
      const int id = e[0], j1 = e[1], j2 = e[2], js = e[3];
      if (j < j1 || j > j2 || (j - j1) % js) continue;
      const int w0 = e[5], nw = e[6];
      int inside = 0;
      for (int w = w0; w < w0 + nw; ++w)
        if (b >= win[2 * w] && b <= win[2 * w + 1]) { inside = 1; break; }
      if (!inside) continue;
      __global const int * di = dio + (size_t) (id + ndr) * ndat;
      __global const int * pi = pio + (size_t) (id + ndr) * npil;
      float m = 0.0f;
      for (int k = 0; k < ndat; ++k)
        {
          const int bb = b + di[k];
          if (bb >= 0 && bb < nb0) m = m + logw[(size_t) (j + drow[k]) * nb0 + bb];
        }
      for (int k = 0; k < npil; ++k)
        {
          const int bb = b + pi[k];
          if (bb >= 0 && bb < nb) m = m + cp[((size_t) k * nj + j) * nb + bb];
        }
      if (id != 0) m = m - drpen;
      if (e[4])
        { if (m > bestx) { bestx = m; bidx = id; touchedx = 1; } }
      else
        { if (m > best) { best = m; bid = id; touched = 1; } }
    }
  if (touched) { metr[cell] = best; idr[cell] = bid; }
  if (touchedx) { metx[cell] = bestx; idx[cell] = bidx; }
}
