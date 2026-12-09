/* DUBX GPU decoding: the C interface of dubxgpu.dll.
 *
 * The DLL is optional.  The program (DubxGpu.hpp) and the decoders jt9 and
 * dubwide (lib/dub/dub_gpu.c) load it at run time; without it, or without a
 * usable OpenCL device, everything runs on the CPU exactly as before.  The DLL
 * itself loads OpenCL.dll at run time too, so it starts on any computer.
 *
 * Every function returns 0 on success; any other value means "do it on the CPU".
 */
#ifndef DUBXGPU_H
#define DUBXGPU_H

#ifdef _WIN32
#  ifdef DUBXGPU_BUILD
#    define DUBXGPU_API __declspec(dllexport)
#  else
#    define DUBXGPU_API __declspec(dllimport)
#  endif
#else
#  define DUBXGPU_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define DUBXGPU_ABI 1

/* ABI version of this DLL (DUBXGPU_ABI).  Callers refuse a DLL of another version. */
DUBXGPU_API int dubxgpu_abi (void);

/* 1 if a usable OpenCL device was found: the kernels compile on it and give the
   CPU's result bit for bit on a built-in test.  The context is kept for dubxgpu_sync_maps. */
DUBXGPU_API int dubxgpu_available (void);

/* UTF-8 name of that device ("NVIDIA GeForce RTX 5070 Ti Laptop GPU"),
   NUL-terminated if it fits; returns its length, 0 if there is none. */
DUBXGPU_API int dubxgpu_device_name (char * buf, int n);

/* For a settings window: 1 if there is a usable device, its name in buf (as
   dubxgpu_device_name).  The device is tried and then released again, so that the
   caller's process keeps no OpenCL context.  The answer is remembered. */
DUBXGPU_API int dubxgpu_probe (char * buf, int n);

/* The last error, for the decoder's debugging output. */
DUBXGPU_API int dubxgpu_last_error (char * buf, int n);

/* DUB sync maps (lib/dub/dub2.f90, drift_map/frame_metric): for every cell
   (b, j), b = 0..nb0-1, j = 0..nj-1 (nj = j0max+1), go through the drift
   passes in order, and for every pass that holds (b, j)

     m = 0;  m += logw[b+dio, j+drow]  (data symbols, in order, if 0 <= b+dio < nb0)
             m += cp[b+pio, j, k]      (pilots, in order, if 0 <= b+pio < nb)
     if (id != 0) m -= drpen;
     if (m > best) { best = m; bestid = id; }      (metr/idrr, or metx/idx if wide)

   exactly as the Fortran does it, so that the maps are the same bit for bit.

   pass[8*p ..]: id, j1, j2, js, wide (0/1), first window, number of windows, 0
   win[2*w ..]:  b1, b2 (inclusive) of window w
   dio[(id+ndr)*ndat + k], pio[(id+ndr)*npil + k], drow[k]
   logw: nb0 x nfr (column-major, b fastest), cp: nb x nj x npil
   metr, idr (and metx, idx if wide passes exist): nb0 x nj, read and written. */
DUBXGPU_API int dubxgpu_sync_maps (int nb0, int nb, int nfr, int nj, int ndr,
                                   int ndat, int npil, float drpen,
                                   const float * logw, const float * cp,
                                   const int * dio, const int * pio, const int * drow,
                                   int npass, const int * pass,
                                   int nwin, const int * win,
                                   float * metr, int * idr,
                                   float * metx, int * idx);

#ifdef __cplusplus
}
#endif

#endif
