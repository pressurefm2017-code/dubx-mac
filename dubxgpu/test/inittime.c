/* Time of the OpenCL start-up in dubxgpu: dubxgpu_available () (first call) and a second call.
   Built against dubxgpu.dll, or with -DINST against an instrumented copy of dubxgpu.c. */
#include <stdio.h>
#include <windows.h>
#include "dubxgpu.h"

static double now (void)
{
  static LARGE_INTEGER f;
  LARGE_INTEGER c;
  if (!f.QuadPart) QueryPerformanceFrequency (&f);
  QueryPerformanceCounter (&c);
  return (double) c.QuadPart / (double) f.QuadPart;
}

int main (void)
{
  double t0 = now ();
  int ok = dubxgpu_available ();
  double t1 = now ();
  int ok2 = dubxgpu_available ();
  double t2 = now ();
  char nm[256] = "", er[600] = "";
  dubxgpu_device_name (nm, sizeof nm);
  dubxgpu_last_error (er, sizeof er);
  printf ("available %d (%s%s) first call %.1f ms, second %d %.3f ms\n", ok, nm, er[0] ? er : "",
          1e3 * (t1 - t0), ok2, 1e3 * (t2 - t1));
  return !ok;
}
