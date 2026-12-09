/* DUB decoders (jt9, dubwide): the optional GPU, dubxgpu.dll, loaded at run time.
 *
 * On or off, asked before every decode (so that a change in Settings takes effect
 * at the next period, without restarting the decoder):
 *   DUBX_GPU_FLAG   path of a file the program writes: "1" = GPU, anything else = CPU
 *   DUBX_GPU_DECODE "1" = GPU (when there is no flag file; tests and the command line)
 * DUBX_GPU_CHECK=1: compute on both and compare (debugging; the CPU result is kept).
 * DUBX_GPU_WAIT=1: wait for the GPU to start instead of decoding on the CPU meanwhile (tests).
 * Any failure of the GPU switches it off for the rest of the process: the decoder
 * then works on the CPU as if it had never been asked for.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../dubxgpu/dubxgpu.h"

#ifdef _WIN32
#  include <windows.h>
static void * dll_open (void)
{
  /* Next to the program first, then the usual search. */
  char path[MAX_PATH];
  DWORD n = GetModuleFileNameA (NULL, path, MAX_PATH);
  if (n > 0 && n < MAX_PATH)
    {
      char * s = strrchr (path, '\\');
      if (s && (size_t) (s - path) + 13 < MAX_PATH)
        {
          strcpy (s + 1, "dubxgpu.dll");
          HMODULE h = LoadLibraryExA (path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
          if (h) return (void *) h;
        }
    }
  return (void *) LoadLibraryA ("dubxgpu.dll");
}
static void * dll_sym (void * h, const char * s) { return (void *) GetProcAddress ((HMODULE) h, s); }
static SRWLOCK lock_ = SRWLOCK_INIT;
static void lock (void) { AcquireSRWLockExclusive (&lock_); }
static void unlock (void) { ReleaseSRWLockExclusive (&lock_); }
static DWORD WINAPI warm_thread (LPVOID arg);
static void start_warm (void)
{
  HANDLE h = CreateThread (NULL, 0, warm_thread, NULL, 0, NULL);
  if (h) CloseHandle (h);
}
#else
#  include <dlfcn.h>
static void * dll_open (void)
{
  void * h = dlopen ("dubxgpu.so", RTLD_NOW | RTLD_LOCAL);
  return h ? h : dlopen ("libdubxgpu.so", RTLD_NOW | RTLD_LOCAL);
}
static void * dll_sym (void * h, const char * s) { return dlsym (h, s); }
#  include <pthread.h>
static pthread_mutex_t lock_ = PTHREAD_MUTEX_INITIALIZER;
static void lock (void) { pthread_mutex_lock (&lock_); }
static void unlock (void) { pthread_mutex_unlock (&lock_); }
static void * warm_thread (void * arg);
static void start_warm (void)
{
  pthread_t t;
  if (pthread_create (&t, NULL, warm_thread, NULL) == 0) pthread_detach (t);
}
#endif

typedef int (*abi_t) (void);
typedef int (*avail_t) (void);
typedef int (*str_t) (char *, int);
typedef int (*sync_t) (int, int, int, int, int, int, int, float, const float *, const float *,
                       const int *, const int *, const int *, int, const int *, int, const int *,
                       float *, int *, float *, int *);

static int loaded_ = 0;        /* 0 not tried, 2 starting, 1 usable, -1 not usable (or failed) */
#define STATE() __atomic_load_n (&loaded_, __ATOMIC_ACQUIRE)
#define SET_STATE(v) __atomic_store_n (&loaded_, (v), __ATOMIC_RELEASE)
static avail_t p_avail;
static str_t p_name, p_err;
static sync_t p_sync;

static int load_locked (void)
{
  int st = STATE ();
  if (st == 1 || st == -1) return st > 0;
  SET_STATE (2);                 /* decodes meanwhile go to the CPU instead of waiting */
  int ok = 0;
  void * h = dll_open ();
  if (!h) goto out;
  abi_t abi = (abi_t) dll_sym (h, "dubxgpu_abi");
  p_avail = (avail_t) dll_sym (h, "dubxgpu_available");
  p_name = (str_t) dll_sym (h, "dubxgpu_device_name");
  p_err = (str_t) dll_sym (h, "dubxgpu_last_error");
  p_sync = (sync_t) dll_sym (h, "dubxgpu_sync_maps");
  if (!abi || abi () != DUBXGPU_ABI || !p_avail || !p_name || !p_err || !p_sync) goto out;
  if (!p_avail ()) goto out;
  ok = 1;
out:
  SET_STATE (ok ? 1 : -1);
  return ok;
}

/* Starting OpenCL takes most of a second (platforms, context, kernels): done once
   per process, and when the GPU is wanted at start-up, in the background while the
   decoder waits for its first period. */
static int load (void)
{
  lock ();
  int r = load_locked ();
  unlock ();
  return r;
}

/* The flag file: *found if it could be read, and then 1 if it says "GPU".
   (Windows: the path as wide characters, whatever the code page - a user name in
   another script must not switch the GPU off without a word.) */
static int flag_file (int * found)
{
  FILE * fp = NULL;
  *found = 0;
#ifdef _WIN32
  wchar_t path[1024];
  DWORD n = GetEnvironmentVariableW (L"DUBX_GPU_FLAG", path, 1024);
  if (n > 0 && n < 1024) fp = _wfopen (path, L"rb");
#else
  const char * f = getenv ("DUBX_GPU_FLAG");
  if (f && *f) fp = fopen (f, "rb");
#endif
  if (!fp) return 0;
  int c = fgetc (fp);
  fclose (fp);
  *found = 1;
  return c == '1';
}

static int env_is_1 (const char * name)
{
  const char * e = getenv (name);
  return e && *e == '1';
}

static int wanted (void)
{
  int found;
  int on = flag_file (&found);
  return found ? on : env_is_1 ("DUBX_GPU_DECODE");
}

#ifdef _WIN32
static DWORD WINAPI warm_thread (LPVOID arg) { (void) arg; load (); return 0; }
#else
static void * warm_thread (void * arg) { (void) arg; load (); return NULL; }
#endif

/* Start OpenCL in the background, once. */
static void kick (void)
{
  int expect = 0;
  if (__atomic_compare_exchange_n (&loaded_, &expect, 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    start_warm ();
}

static int wanted (void);
__attribute__((constructor)) static void dub_gpu_warm (void)
{
  if (wanted ()) kick ();
}

/* 1 if this decode should use the GPU. */
int dub_gpu_on (void)
{
  int st = STATE ();
  if (st == -1) return 0;              /* not usable, or failed */
  if (!wanted ()) return 0;
  if (st == 1) return 1;
  if (st == 0) kick ();                /* switched on just now: start in the background */
  /* still starting: this decode goes to the CPU - except in tests, which wait
     (DUBX_GPU_WAIT=1, DUBX_GPU_CHECK=1) so that every map is the GPU's */
  if (env_is_1 ("DUBX_GPU_WAIT") || env_is_1 ("DUBX_GPU_CHECK")) return load ();
  return 0;
}

/* (the decoder's OpenMP threads never call the functions below at the same time:
   the sync maps are computed outside the parallel regions) */

/* 1 if the GPU result is to be compared with the CPU's (DUBX_GPU_CHECK=1). */
int dub_gpu_check (void)
{
  return env_is_1 ("DUBX_GPU_CHECK");
}

/* The decoder found the GPU's result wrong (dub2.f90, gpu_sync): no more GPU in this process. */
void dub_gpu_fail (void)
{
  fprintf (stderr, "dubxgpu: result check failed, decoding on the CPU from now on\n");
  SET_STATE (-1);
}

/* After a failure: no more GPU in this process; the reason goes to stderr. */
static void give_up (const char * what)
{
  char msg[512] = "";
  if (p_err) p_err (msg, sizeof msg);
  fprintf (stderr, "dubxgpu: %s failed (%s), decoding on the CPU from now on\n", what, msg);
  SET_STATE (-1);
}

int dub_gpu_sync_maps (int nb0, int nb, int nfr, int nj, int ndr, int ndat, int npil, float drpen,
                       const float * logw, const float * cp, const int * dio, const int * pio,
                       const int * drow, int npass, const int * pass, int nwin, const int * win,
                       float * metr, int * idr, float * metx, int * idx)
{
  if (STATE () != 1) return 1;
  int rc = p_sync (nb0, nb, nfr, nj, ndr, ndat, npil, drpen, logw, cp, dio, pio, drow,
                   npass, pass, nwin, win, metr, idr, metx, idx);
  if (rc) give_up ("sync maps");
  return rc;
}

/* Name of the device in use, for the debugging output: blank-padded to n. */
void dub_gpu_name (char * buf, int n)
{
  char tmp[256] = "";
  if (STATE () == 1 && p_name) p_name (tmp, sizeof tmp);
  int len = (int) strlen (tmp);
  for (int i = 0; i < n; ++i) buf[i] = i < len ? tmp[i] : ' ';
}
