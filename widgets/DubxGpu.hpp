#ifndef DUBX_GPU_HPP
#define DUBX_GPU_HPP

// DUBX: GPU decoding, the program's side.  The GPU code lives in dubxgpu.dll,
// loaded on first use with QLibrary (no link-time dependency): without the DLL,
// without a suitable video card or driver, every function here says "no GPU"
// and the decoder runs on the CPU as before.
//
// Setting: [Common]/DubxGpuDecode  0 = CPU (stock), 1 = GPU (falls back to CPU).
// The decoders (jt9, dubwide) learn it from a small flag file whose path is in the
// environment variable DUBX_GPU_FLAG: call dubxGpuApplySetting once before the
// decoders are started (it sets the variable in this program's environment) and
// again whenever the setting changes (it rewrites the file; the decoders read it
// before every decode, so no restart is needed).  A decoder that is started with
// an environment of its own (jt9: ShmemDecoderBackend) must be given the variable.
//
// DLL exports (C) used here:
//   int  dubxgpu_probe(char * buf, int n);        1 if a usable device was found, its
//                                                 UTF-8 name in buf; nothing stays open
//   int  dubxgpu_available(void);                 the same for an older DLL (the device
//   int  dubxgpu_device_name(char * buf, int n);  then stays open in this program)

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QLibrary>
#include <QString>
#include <QtGlobal>

#ifdef Q_OS_WIN
#include <stdlib.h>
#endif

namespace dubxgpu_detail
{
  struct Api
  {
    bool probed = false;
    bool ok = false;
    QString device;
  };

  inline Api & api ()
  {
    static Api a;
    if (!a.probed)
      {
        a.probed = true;
        using NameFn = int (*) (char *, int);
        using AvailFn = int (*) ();
        static QLibrary lib {QStringLiteral ("dubxgpu")};
        if (lib.load ())
          {
            QByteArray buf (256, '\0');
            bool found = false;
            if (auto probe = reinterpret_cast<NameFn> (lib.resolve ("dubxgpu_probe")))
              {
                found = probe (buf.data (), buf.size () - 1) != 0;
              }
            else
              {
                auto avail = reinterpret_cast<AvailFn> (lib.resolve ("dubxgpu_available"));
                auto name = reinterpret_cast<NameFn> (lib.resolve ("dubxgpu_device_name"));
                found = avail && name && avail () && name (buf.data (), buf.size () - 1) > 0;
              }
            if (found)
              {
                a.device = QString::fromUtf8 (buf.constData ()).trimmed ();
                a.ok = !a.device.isEmpty ();
              }
          }
      }
    return a;
  }

  // the file through which the decoders are told; an already set DUBX_GPU_FLAG is kept
  inline QString flagFile (QString const& dataDir)
  {
    if (qEnvironmentVariableIsEmpty ("DUBX_GPU_FLAG"))
      {
        auto const path = QDir::toNativeSeparators (QDir {dataDir}.absoluteFilePath (QStringLiteral ("dubxgpu.flag")));
#ifdef Q_OS_WIN
        // wide, so that a folder with letters outside the system code page works too
        _wputenv_s (L"DUBX_GPU_FLAG", reinterpret_cast<wchar_t const *> (path.utf16 ()));
#else
        qputenv ("DUBX_GPU_FLAG", QFile::encodeName (path));
#endif
      }
    return qEnvironmentVariable ("DUBX_GPU_FLAG");
  }
}

// Name of the video card used for decoding; empty if there is none (or no DLL).
// The first call tries the card out (up to about a second if it has to wake up).
inline QString dubxGpuDeviceName ()
{
  return dubxgpu_detail::api ().device;
}

// True if GPU decoding can be switched on.
inline bool dubxGpuDecodeAvailable ()
{
  return dubxgpu_detail::api ().ok;
}

// Tell the decoders whether to use the GPU.  dataDir: the program's writeable
// data directory (any directory both sides can read will do).
inline void dubxGpuApplySetting (bool gpuOn, QString const& dataDir)
{
  QFile f {dubxgpu_detail::flagFile (dataDir)};
  if (f.open (QIODevice::WriteOnly | QIODevice::Truncate))
    f.write (gpuOn ? "1\n" : "0\n");
}

#endif
