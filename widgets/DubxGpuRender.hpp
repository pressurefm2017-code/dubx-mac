// -*- Mode: C++ -*-
#ifndef DUBX_GPU_RENDER_HPP_
#define DUBX_GPU_RENDER_HPP_

// DUBX: the waterfall and spectrum drawn on the video card.
//
// Setting [Common]/DubxGpuRender: 0 = processor (the stock QPixmap path of CPlotter),
// 1 = video card (OpenGL through a QOpenGLWidget inside the plotter).  Without the key
// the video card is used only if an OpenGL 2.1 (or OpenGL ES 2) context can be made, the
// renderer is a real video card (not a software rasteriser) and the session is not a
// remote desktop.  If OpenGL fails while the program runs, the plotter goes back to the
// processor by itself and the failure is logged once.
//
// Nothing of this is found out while the program starts.  The processor draws the waterfall
// at once; a moment after the window is up OpenGL is probed, and only when it works does
// render() become 1 and the plotters change over.  A failure (of the probe or of a
// plotter's view) is remembered in [Common]/DubxGpuRenderFailed together with the driver
// it happened with ("GL_RENDERER / GL_VERSION", a line feed, the reason), so the next start
// does not try the same driver again.  The key goes when the user changes the setting or
// when the probe finds another driver.
//
// The environment variable DUBX_GL_FAIL makes every OpenGL start fail (to test the
// fallback); DUBX_GPU_RENDER=0|1 overrides the setting, without the probe; DUBX_GL_SAMPLES
// sets the multisampling of the view (default 4, which makes the GL paint engine's
// antialiasing match the raster engine's).

#include <functional>

#include <QImage>
#include <QObject>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QRect>
#include <QString>
#include <QVector>

// QOpenGLFunctions pulls in <windows.h> on Windows; its MessageBox macro would turn the
// program's MessageBox class into MessageBoxA in every file that includes this one.
#ifdef MessageBox
#undef MessageBox
#endif

class QPainter;

namespace DubxGpuRender
{
  QString const& renderKey ();        // "DubxGpuRender"
  QString const& decodeKey ();        // "DubxGpuDecode"
  QString const& failedKey ();        // "DubxGpuRenderFailed"

  struct Probe
  {
    bool ok {false};                  // an OpenGL >= 2.1 / ES >= 2 context could be made
    bool software {false};            // ... but it is a software rasteriser
    QString renderer;                 // GL_RENDERER
    QString version;                  // GL_VERSION
    QString why;                      // if not ok
  };
  Probe const& probe ();              // made once, in the GUI thread: never while starting
  QString signature ();               // "GL_RENDERER / GL_VERSION" of the probe, "" without one
  bool remoteSession ();              // Windows remote desktop
  int defaultRender ();               // the value used while the key is absent (probes)

  // What the settings say, told while the program starts; nothing is probed here.  wanted:
  // the key (1 = video card); automatic: there is no key; remembered: failedKey () as the
  // last run left it.  settle () follows by itself a moment after the event loop has
  // started.
  void configure (int wanted, bool automatic, QString const& remembered);
  // Probes OpenGL if that has not been done since configure () and decides who draws; the
  // Settings dialog calls it to have the answer before it is shown.
  void settle ();

  int render ();                      // 0 processor, 1 video card (what the plotters follow)
  void setRender (int);               // the user's choice in Settings: a failure is forgotten
                                      // and OpenGL tried again; tells every plotter

  // A failure of OpenGL at run time: logged once and remembered for the next start; the
  // video card is not tried again until the setting is changed or the driver is another.
  void reportFailure (QString const& why);
  bool failed ();
  QString failure ();
  void setActiveRenderer (QString const&);
  QString activeRenderer ();          // GL_RENDERER of a plotter that draws on the video card

  class Notifier : public QObject
  {
    Q_OBJECT
  public:
    using QObject::QObject;
    Q_SIGNAL void renderChanged (int) const;
    // to be kept under failedKey (): "driver\nreason", or nothing to remove the key
    Q_SIGNAL void failureRemembered (QString const&) const;
  };
  Notifier * notifier ();
}

// The OpenGL view of a CPlotter: a child that covers the plotter.  The plotter paints
// through it with QPainter (ruler, spectrum, overlays: the GL paint engine) and asks it
// to draw the waterfall from a ring buffer of rows kept as a texture.  Mouse events go
// through to the plotter.
class PlotterGLView : public QOpenGLWidget, protected QOpenGLFunctions
{
  Q_OBJECT

public:
  using PaintFunction = std::function<void (QPainter&)>;
  explicit PlotterGLView (QWidget * parent);
  ~PlotterGLView () override;

  void setPaintFunction (PaintFunction f) {m_paint = std::move (f);}
  bool working () const {return m_ok;}

  // The waterfall: ring is the history, RGB32, one row per spectrum; logical row 0 (the
  // newest) is ring row head.  Rows listed in dirty (ring rows) or all rows if allDirty are
  // sent to the texture first; both are cleared.  target is in widget coordinates, one
  // texel per logical pixel and sampled like QPainter::drawPixmap without smoothing.
  void drawRing (QPainter&, QImage const& ring, int head, QVector<int>& dirty, bool& allDirty,
                 QRect const& target);

  Q_SIGNAL void failed (QString const& why);

protected:
  void initializeGL () override;
  void paintGL () override;
  void showEvent (QShowEvent *) override;

private:
  void fail (QString const& why);
  void releaseGL ();

  PaintFunction m_paint;
  QOpenGLShaderProgram * m_program {nullptr};
  GLuint m_texture {0};
  QSize m_texSize;
  bool m_ok {false};
  bool m_failed {false};
  bool m_functionsReady {false};
  int m_maxTexture {0};
  QMetaObject::Connection m_contextConnection;
};

#endif
