/* DUBX GPU decoding: dubxgpu.dll.  See dubxgpu.h.
 *
 * OpenCL 1.2, loaded from OpenCL.dll (libOpenCL.so.1) at run time: the DLL
 * starts on a computer without any OpenCL and then reports "no device".
 * Device choice: DUBX_GPU_DEVICE (part of the name) if set, otherwise the GPU
 * with the most compute units x clock, a discrete card before an integrated one.
 * DUBX_GPU_ALLOW_CPU=1 (tests only) accepts an OpenCL CPU device too.
 * Before a device is used its result is compared with the CPU's (self_test).
 */
#define DUBXGPU_BUILD
#define CL_TARGET_OPENCL_VERSION 120
#include "dubxgpu.h"
#include "dubxgpu_kernels.h"   /* generated: static const char dubxgpu_kernel_src[] */

#include <CL/cl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
typedef HMODULE lib_t;
static lib_t lib_open (void) { return LoadLibraryA ("OpenCL.dll"); }
static void * lib_sym (lib_t l, const char * s) { return (void *) GetProcAddress (l, s); }
static SRWLOCK lock_ = SRWLOCK_INIT;
static void lock (void) { AcquireSRWLockExclusive (&lock_); }
static void unlock (void) { ReleaseSRWLockExclusive (&lock_); }
#else
#  include <dlfcn.h>
#  include <pthread.h>
typedef void * lib_t;
static lib_t lib_open (void)
{
  lib_t l = dlopen ("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL);
  return l ? l : dlopen ("libOpenCL.so", RTLD_NOW | RTLD_LOCAL);
}
static void * lib_sym (lib_t l, const char * s) { return dlsym (l, s); }
static pthread_mutex_t lock_ = PTHREAD_MUTEX_INITIALIZER;
static void lock (void) { pthread_mutex_lock (&lock_); }
static void unlock (void) { pthread_mutex_unlock (&lock_); }
#endif

/* ---- OpenCL entry points ------------------------------------------------ */
#define CLFN(ret, name, args) typedef ret (CL_API_CALL * name##_t) args; static name##_t p_##name;
CLFN (cl_int, clGetPlatformIDs, (cl_uint, cl_platform_id *, cl_uint *))
CLFN (cl_int, clGetDeviceIDs, (cl_platform_id, cl_device_type, cl_uint, cl_device_id *, cl_uint *))
CLFN (cl_int, clGetDeviceInfo, (cl_device_id, cl_device_info, size_t, void *, size_t *))
CLFN (cl_context, clCreateContext, (const cl_context_properties *, cl_uint, const cl_device_id *,
                                    void (CL_CALLBACK *) (const char *, const void *, size_t, void *),
                                    void *, cl_int *))
CLFN (cl_command_queue, clCreateCommandQueue, (cl_context, cl_device_id, cl_command_queue_properties, cl_int *))
CLFN (cl_program, clCreateProgramWithSource, (cl_context, cl_uint, const char **, const size_t *, cl_int *))
CLFN (cl_int, clBuildProgram, (cl_program, cl_uint, const cl_device_id *, const char *,
                               void (CL_CALLBACK *) (cl_program, void *), void *))
CLFN (cl_int, clGetProgramBuildInfo, (cl_program, cl_device_id, cl_program_build_info, size_t, void *, size_t *))
CLFN (cl_kernel, clCreateKernel, (cl_program, const char *, cl_int *))
CLFN (cl_mem, clCreateBuffer, (cl_context, cl_mem_flags, size_t, void *, cl_int *))
CLFN (cl_int, clReleaseMemObject, (cl_mem))
CLFN (cl_int, clSetKernelArg, (cl_kernel, cl_uint, size_t, const void *))
CLFN (cl_int, clEnqueueWriteBuffer, (cl_command_queue, cl_mem, cl_bool, size_t, size_t, const void *,
                                     cl_uint, const cl_event *, cl_event *))
CLFN (cl_int, clEnqueueReadBuffer, (cl_command_queue, cl_mem, cl_bool, size_t, size_t, void *,
                                    cl_uint, const cl_event *, cl_event *))
CLFN (cl_int, clEnqueueNDRangeKernel, (cl_command_queue, cl_kernel, cl_uint, const size_t *, const size_t *,
                                       const size_t *, cl_uint, const cl_event *, cl_event *))
CLFN (cl_int, clFinish, (cl_command_queue))
CLFN (cl_int, clReleaseKernel, (cl_kernel))
CLFN (cl_int, clReleaseProgram, (cl_program))
CLFN (cl_int, clReleaseCommandQueue, (cl_command_queue))
CLFN (cl_int, clReleaseContext, (cl_context))

static int load_cl (lib_t l)
{
#define LOAD(name) if (!(p_##name = (name##_t) lib_sym (l, #name))) return 0;
  LOAD (clGetPlatformIDs) LOAD (clGetDeviceIDs) LOAD (clGetDeviceInfo) LOAD (clCreateContext)
  LOAD (clCreateCommandQueue) LOAD (clCreateProgramWithSource) LOAD (clBuildProgram)
  LOAD (clGetProgramBuildInfo) LOAD (clCreateKernel) LOAD (clCreateBuffer) LOAD (clReleaseMemObject)
  LOAD (clSetKernelArg) LOAD (clEnqueueWriteBuffer) LOAD (clEnqueueReadBuffer)
  LOAD (clEnqueueNDRangeKernel) LOAD (clFinish)
  LOAD (clReleaseKernel) LOAD (clReleaseProgram) LOAD (clReleaseCommandQueue) LOAD (clReleaseContext)
#undef LOAD
  return 1;
}

/* ---- State ---------------------------------------------------------------- */
static int probed_;
static int ok_;
static char name_[256];
static char err_[1024];
static cl_device_id dev_;
static cl_context ctx_;
static cl_command_queue q_;
static cl_program prog_;
static cl_kernel k_sync_;

typedef struct { cl_mem m; size_t size; } buf_t;
enum { B_LOGW, B_CP, B_DIO, B_PIO, B_DROW, B_PASS, B_WIN, B_METR, B_IDR, B_METX, B_IDX, NBUF };
static buf_t buf_[NBUF];

static void set_err (const char * fmt, ...)
{
  va_list ap;
  va_start (ap, fmt);
  vsnprintf (err_, sizeof err_, fmt, ap);
  va_end (ap);
}

static int buf_need (int i, size_t size)
{
  cl_int e;
  if (size == 0) size = 4;
  if (buf_[i].m && buf_[i].size >= size) return 1;
  if (buf_[i].m) p_clReleaseMemObject (buf_[i].m);
  buf_[i].m = 0;
  buf_[i].size = 0;
  size_t want = size + size / 4;                 /* some room for the next, larger call */
  buf_[i].m = p_clCreateBuffer (ctx_, CL_MEM_READ_WRITE, want, NULL, &e);
  if (e != CL_SUCCESS || !buf_[i].m)
    {
      buf_[i].m = p_clCreateBuffer (ctx_, CL_MEM_READ_WRITE, size, NULL, &e);
      want = size;
    }
  if (e != CL_SUCCESS || !buf_[i].m) { set_err ("clCreateBuffer(%zu): %d", size, (int) e); buf_[i].m = 0; return 0; }
  buf_[i].size = want;
  return 1;
}

static int put (int i, const void * p, size_t size)
{
  if (!buf_need (i, size)) return 0;
  if (!p) return 1;
  cl_int e = p_clEnqueueWriteBuffer (q_, buf_[i].m, CL_FALSE, 0, size, p, 0, NULL, NULL);
  if (e != CL_SUCCESS) { set_err ("clEnqueueWriteBuffer: %d", (int) e); return 0; }
  return 1;
}

static int get (int i, void * p, size_t size)
{
  cl_int e = p_clEnqueueReadBuffer (q_, buf_[i].m, CL_TRUE, 0, size, p, 0, NULL, NULL);
  if (e != CL_SUCCESS) { set_err ("clEnqueueReadBuffer: %d", (int) e); return 0; }
  return 1;
}

static int ci_match (const char * hay, const char * needle)
{
  size_t n = strlen (needle);
  for (; *hay; ++hay)
    {
      size_t i = 0;
      while (i < n && hay[i] && (hay[i] | 32) == (needle[i] | 32)) ++i;
      if (i == n) return 1;
    }
  return 0;
}

static int run_sync (int nb0, int nb, int nfr, int nj, int ndr, int ndat, int npil, float drpen,
                     const float * logw, const float * cp, const int * dio, const int * pio,
                     const int * drow, int npass, const int * pass, int nwin, const int * win,
                     float * metr, int * idr, float * metx, int * idx);
static int self_test (void);

/* The device, the context and the kernels.  1 if all of it works. */
static int try_init (void)
{
  static int cl_loaded;
  if (!cl_loaded)
    {
      lib_t l = lib_open ();
      if (!l) { set_err ("no OpenCL runtime"); return 0; }
      if (!load_cl (l)) { set_err ("OpenCL runtime too old"); return 0; }
      cl_loaded = 1;
    }

  cl_platform_id plat[16];
  cl_uint np = 0;
  if (p_clGetPlatformIDs (16, plat, &np) != CL_SUCCESS || np == 0) { set_err ("no OpenCL platform"); return 0; }
  const char * want = getenv ("DUBX_GPU_DEVICE");
  const char * anyc = getenv ("DUBX_GPU_ALLOW_CPU");          /* tests: an OpenCL CPU device (pocl) will do */
  cl_device_type dtype = anyc && *anyc == '1' ? CL_DEVICE_TYPE_ALL : CL_DEVICE_TYPE_GPU;
  double best_score = -1.0;
  cl_device_id best = 0;
  for (cl_uint p = 0; p < np && p < 16; ++p)
    {
      cl_device_id d[16];
      cl_uint nd = 0;
      if (p_clGetDeviceIDs (plat[p], dtype, 16, d, &nd) != CL_SUCCESS) continue;
      for (cl_uint i = 0; i < nd && i < 16; ++i)
        {
          char nm[256] = "", ver[128] = "";
          cl_uint cu = 0, mhz = 0;
          cl_bool unified = CL_FALSE, avail = CL_FALSE;
          p_clGetDeviceInfo (d[i], CL_DEVICE_NAME, sizeof nm - 1, nm, NULL);
          p_clGetDeviceInfo (d[i], CL_DEVICE_VERSION, sizeof ver - 1, ver, NULL);
          p_clGetDeviceInfo (d[i], CL_DEVICE_MAX_COMPUTE_UNITS, sizeof cu, &cu, NULL);
          p_clGetDeviceInfo (d[i], CL_DEVICE_MAX_CLOCK_FREQUENCY, sizeof mhz, &mhz, NULL);
          p_clGetDeviceInfo (d[i], CL_DEVICE_HOST_UNIFIED_MEMORY, sizeof unified, &unified, NULL);
          p_clGetDeviceInfo (d[i], CL_DEVICE_AVAILABLE, sizeof avail, &avail, NULL);
          if (!avail) continue;
          int major = 0, minor = 0;
          if (sscanf (ver, "OpenCL %d.%d", &major, &minor) != 2 || major * 10 + minor < 12) continue;
          double score = (double) cu * (double) (mhz ? mhz : 1000);
          if (!unified) score *= 4.0;                  /* a discrete card first */
          if (want && *want && ci_match (nm, want)) score += 1e12;
          if (score > best_score) { best_score = score; best = d[i]; snprintf (name_, sizeof name_, "%s", nm); }
        }
    }
  if (!best) { name_[0] = 0; set_err ("no OpenCL 1.2 GPU"); return 0; }
  dev_ = best;

  cl_int e;
  ctx_ = p_clCreateContext (NULL, 1, &dev_, NULL, NULL, &e);
  if (e != CL_SUCCESS) { set_err ("clCreateContext: %d", (int) e); return 0; }
  q_ = p_clCreateCommandQueue (ctx_, dev_, 0, &e);
  if (e != CL_SUCCESS) { set_err ("clCreateCommandQueue: %d", (int) e); return 0; }
  const char * src = dubxgpu_kernel_src;
  prog_ = p_clCreateProgramWithSource (ctx_, 1, &src, NULL, &e);
  if (e != CL_SUCCESS) { set_err ("clCreateProgramWithSource: %d", (int) e); return 0; }
  e = p_clBuildProgram (prog_, 1, &dev_, "-cl-std=CL1.2", NULL, NULL);
  if (e != CL_SUCCESS)
    {
      char log[768] = "";
      p_clGetProgramBuildInfo (prog_, dev_, CL_PROGRAM_BUILD_LOG, sizeof log - 1, log, NULL);
      set_err ("clBuildProgram: %d %s", (int) e, log);
      return 0;
    }
  k_sync_ = p_clCreateKernel (prog_, "sync_maps", &e);
  if (e != CL_SUCCESS) { set_err ("clCreateKernel(sync_maps): %d", (int) e); return 0; }
  if (!self_test ()) return 0;
  err_[0] = 0;
  return 1;
}

/* Everything OpenCL holds for us is given back (the library itself stays loaded). */
static void release_all (void)
{
  for (int i = 0; i < NBUF; ++i)
    {
      if (buf_[i].m) p_clReleaseMemObject (buf_[i].m);
      buf_[i].m = 0;
      buf_[i].size = 0;
    }
  if (k_sync_) p_clReleaseKernel (k_sync_);
  if (prog_) p_clReleaseProgram (prog_);
  if (q_) p_clReleaseCommandQueue (q_);
  if (ctx_) p_clReleaseContext (ctx_);
  k_sync_ = 0;
  prog_ = 0;
  q_ = 0;
  ctx_ = 0;
}

static void probe (void)
{
  probed_ = 1;
  ok_ = try_init ();
  if (!ok_ && p_clReleaseContext) release_all ();
}

static int ready (void)
{
  if (!probed_) probe ();
  return ok_;
}

/* ---- Exports ---------------------------------------------------------------- */
DUBXGPU_API int dubxgpu_abi (void) { return DUBXGPU_ABI; }

DUBXGPU_API int dubxgpu_available (void)
{
  lock ();
  int r = ready ();
  unlock ();
  return r;
}

static int copy_out (const char * s, char * buf, int n)
{
  int len = (int) strlen (s);
  if (buf && n > 0)
    {
      int c = len < n - 1 ? len : n - 1;
      memcpy (buf, s, (size_t) c);
      buf[c] = 0;
    }
  return len;
}

DUBXGPU_API int dubxgpu_device_name (char * buf, int n)
{
  lock ();
  int r = ready () ? copy_out (name_, buf, n) : copy_out ("", buf, n);
  unlock ();
  return r;
}

DUBXGPU_API int dubxgpu_last_error (char * buf, int n)
{
  lock ();
  int r = copy_out (err_, buf, n);
  unlock ();
  return r;
}

#define ARG(i, v) if ((e = p_clSetKernelArg (k_sync_, i, sizeof (v), &(v))) != CL_SUCCESS) { set_err ("clSetKernelArg %d: %d", i, (int) e); goto fail; }

/* The kernel on the device (context and kernel exist; the lock is held).  0 if done. */
static int run_sync (int nb0, int nb, int nfr, int nj, int ndr, int ndat, int npil, float drpen,
                     const float * logw, const float * cp, const int * dio, const int * pio,
                     const int * drow, int npass, const int * pass, int nwin, const int * win,
                     float * metr, int * idr, float * metx, int * idx)
{
  cl_int e;
  if (nb0 <= 0 || nj <= 0 || npass <= 0) return 0;
  int has_wide = 0;
  for (int p = 0; p < npass; ++p) if (pass[8 * p + 4]) has_wide = 1;
  if (has_wide && (!metx || !idx)) { set_err ("wide passes without metx"); return 1; }
  {
    size_t const cells = (size_t) nb0 * nj;
    size_t const nid = (size_t) (2 * ndr + 1);
    if (!put (B_LOGW, logw, sizeof (float) * (size_t) nb0 * nfr)) goto fail;
    if (!put (B_CP, cp, sizeof (float) * (size_t) nb * nj * (npil > 0 ? npil : 1))) goto fail;
    if (!put (B_DIO, dio, sizeof (int) * nid * ndat)) goto fail;
    if (!put (B_PIO, pio, sizeof (int) * nid * (npil > 0 ? npil : 1))) goto fail;
    if (!put (B_DROW, drow, sizeof (int) * ndat)) goto fail;
    if (!put (B_PASS, pass, sizeof (int) * 8 * npass)) goto fail;
    if (!put (B_WIN, win, sizeof (int) * 2 * (nwin > 0 ? nwin : 1))) goto fail;
    if (!put (B_METR, metr, sizeof (float) * cells)) goto fail;
    if (!put (B_IDR, idr, sizeof (int) * cells)) goto fail;
    if (!put (B_METX, has_wide ? metx : NULL, sizeof (float) * cells)) goto fail;
    if (!put (B_IDX, has_wide ? idx : NULL, sizeof (int) * cells)) goto fail;
    ARG (0, nb0) ARG (1, nb) ARG (2, nj) ARG (3, ndr) ARG (4, ndat) ARG (5, npil) ARG (6, drpen)
    ARG (7, buf_[B_LOGW].m) ARG (8, buf_[B_CP].m) ARG (9, buf_[B_DIO].m) ARG (10, buf_[B_PIO].m)
    ARG (11, buf_[B_DROW].m) ARG (12, npass) ARG (13, buf_[B_PASS].m) ARG (14, buf_[B_WIN].m)
    ARG (15, buf_[B_METR].m) ARG (16, buf_[B_IDR].m) ARG (17, buf_[B_METX].m) ARG (18, buf_[B_IDX].m)
    ARG (19, has_wide)
    size_t const local[2] = {64, 1};
    size_t const global[2] = {((size_t) nb0 + 63) / 64 * 64, (size_t) nj};
    e = p_clEnqueueNDRangeKernel (q_, k_sync_, 2, NULL, global, local, 0, NULL, NULL);
    if (e != CL_SUCCESS) { set_err ("clEnqueueNDRangeKernel(sync_maps): %d", (int) e); goto fail; }
    if (!get (B_METR, metr, sizeof (float) * cells)) goto fail;
    if (!get (B_IDR, idr, sizeof (int) * cells)) goto fail;
    if (has_wide)
      {
        if (!get (B_METX, metx, sizeof (float) * cells)) goto fail;
        if (!get (B_IDX, idx, sizeof (int) * cells)) goto fail;
      }
    return 0;
  }
fail:
  p_clFinish (q_);      /* the writes still under way read the caller's arrays */
  return 1;
}

/* A small search with a known answer: the kernel on this device against the same
   sums in C, written as the Fortran is (pass by pass), bit for bit.  In the lower
   bins the values are quarters, so that equal sums occur and the order of the
   drifts decides, as it must; in the upper bins they are not, so that the order of
   the additions shows too.  A driver that reorders or loses anything fails here,
   and the device is not used: the decodes must not depend on the video card. */
static int self_test (void)
{
  enum { NB0 = 257, NB = 281, NFR = 40, NJ = 12, NDR = 3, NDAT = 5, NPIL = 2, NID = 2 * NDR + 1,
         NWIN = 3, MAXPASS = 4 * NID, CELLS = NB0 * NJ };
  static const int drow[NDAT] = {0, 8, 16, 24, 27};                 /* NJ - 1 + 27 < NFR */
  static const int win[2 * NWIN] = {0, 99, 130, NB0 - 1, 50, 160};
  static float logw[NB0 * NFR], cp[NB * NJ * NPIL], m[CELLS];
  static float mr[CELLS], mx[CELLS], gr[CELLS], gx[CELLS];
  static int ir[CELLS], ix[CELLS], gir[CELLS], gix[CELLS];
  static int dio[NID * NDAT], pio[NID * NPIL], pass[8 * MAXPASS];
  unsigned r = 12345u;
#define RND() (r = r * 1103515245u + 12345u, (int) ((r >> 16) & 0x7fff))
  for (int i = 0; i < NB0 * NFR; ++i) logw[i] = (i % NB0 < 128 ? 0.25f : 0.2371f) * (float) (RND () % 49 - 24);
  for (int i = 0; i < NB * NJ * NPIL; ++i) cp[i] = (i % NB < 128 ? 0.25f : 0.1913f) * (float) (RND () % 49 - 24);
  for (int i = 0; i < NID * NDAT; ++i) dio[i] = RND () % 23 - 3;      /* off both edges of logw */
  for (int i = 0; i < NID * NPIL; ++i) pio[i] = RND () % 30 - 3;      /* ... and of cp */
  int np = 0;
#define PASS(id_, a, b_, c, w0, nw) do { int * e_ = pass + 8 * np++; e_[0] = (id_); e_[1] = (a); e_[2] = (b_); \
    e_[3] = (c); e_[4] = abs (id_) > 1; e_[5] = (w0); e_[6] = (nw); e_[7] = 0; } while (0)
  for (int id = -NDR; id <= NDR; ++id)
    {
      PASS (id, 1, NJ - 1, 2, 0, 2);
      if (abs (id) <= 1) PASS (id, 0, NJ - 1, 1, 0, 2);
      PASS (id, 0, NJ - 2, 4, 2, 1);
    }
  for (int i = 0; i < CELLS; ++i)
    {
      int kept = i % 7 == 0;                   /* cells with a value from an earlier round */
      mr[i] = gr[i] = kept ? 2.0f : -1.e30f;
      ir[i] = gir[i] = kept ? 9 : 0;
      mx[i] = gx[i] = i % 5 == 0 ? 1.0f : -1.e30f;
      ix[i] = gix[i] = i % 5 == 0 ? -9 : 0;
    }
  for (int p = 0; p < np; ++p)                 /* frame_metric, then drift_map */
    {
      const int * e = pass + 8 * p;
      const int id = e[0];
      for (int j = e[1]; j <= e[2]; j += e[3])
        for (int w = e[5]; w < e[5] + e[6]; ++w)
          {
            const int lo0 = win[2 * w], hi0 = win[2 * w + 1];
            for (int b = lo0; b <= hi0; ++b) m[j * NB0 + b] = 0.0f;
            for (int k = 0; k < NDAT; ++k)
              {
                const int io = dio[(id + NDR) * NDAT + k];
                const int lo = lo0 > -io ? lo0 : -io, hi = hi0 < NB0 - 1 - io ? hi0 : NB0 - 1 - io;
                for (int b = lo; b <= hi; ++b) m[j * NB0 + b] += logw[(j + drow[k]) * NB0 + b + io];
              }
            for (int k = 0; k < NPIL; ++k)
              {
                const int i = pio[(id + NDR) * NPIL + k];
                const int lo = lo0 > -i ? lo0 : -i, hi = hi0 < NB - 1 - i ? hi0 : NB - 1 - i;
                for (int b = lo; b <= hi; ++b) m[j * NB0 + b] += cp[(k * NJ + j) * NB + b + i];
              }
            for (int b = lo0; b <= hi0; ++b)
              {
                const int c = j * NB0 + b;
                float v = m[c];
                if (id) v -= 2.5f;
                if (e[4]) { if (v > mx[c]) { mx[c] = v; ix[c] = id; } }
                else { if (v > mr[c]) { mr[c] = v; ir[c] = id; } }
              }
          }
    }
#undef PASS
#undef RND
  if (run_sync (NB0, NB, NFR, NJ, NDR, NDAT, NPIL, 2.5f, logw, cp, dio, pio, drow, np, pass, NWIN, win,
                gr, gir, gx, gix))
    return 0;                                  /* (the reason is in err_) */
  int bad = 0;
  for (int i = 0; i < CELLS; ++i)
    if (memcmp (&gr[i], &mr[i], sizeof (float)) || gir[i] != ir[i]
        || memcmp (&gx[i], &mx[i], sizeof (float)) || gix[i] != ix[i])
      ++bad;
  if (bad) { set_err ("self-test: %d of %d cells differ from the CPU on %s", bad, (int) CELLS, name_); return 0; }
  return 1;
}

DUBXGPU_API int dubxgpu_sync_maps (int nb0, int nb, int nfr, int nj, int ndr,
                                   int ndat, int npil, float drpen,
                                   const float * logw, const float * cp,
                                   const int * dio, const int * pio, const int * drow,
                                   int npass, const int * pass,
                                   int nwin, const int * win,
                                   float * metr, int * idr,
                                   float * metx, int * idx)
{
  int rc = 1;
  lock ();
  if (ready ())
    rc = run_sync (nb0, nb, nfr, nj, ndr, ndat, npil, drpen, logw, cp, dio, pio, drow,
                   npass, pass, nwin, win, metr, idr, metx, idx);
  unlock ();
  return rc;
}

/* For the program's settings window: is there a device that works, and its name.
   The device is tried in full (context, kernels, self-test) and then let go again:
   the program itself computes nothing on it, and a context kept open would hold
   memory and keep a laptop's video card awake for as long as the program runs. */
DUBXGPU_API int dubxgpu_probe (char * buf, int n)
{
  static int done, usable;
  static char found[256];
  lock ();
  if (!done)
    {
      int const was_up = probed_ && ok_;       /* (in use by this process: leave it alone) */
      usable = ready ();
      snprintf (found, sizeof found, "%s", usable ? name_ : "");
      if (!was_up)
        {
          if (p_clReleaseContext) release_all ();
          probed_ = 0;
          ok_ = 0;
        }
      done = 1;
    }
  copy_out (found, buf, n);
  int r = usable;
  unlock ();
  return r;
}
