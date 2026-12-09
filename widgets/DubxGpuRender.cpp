#include "DubxGpuRender.hpp"

#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QPainter>
#include <QShowEvent>
#include <QSurfaceFormat>
#include <QTimer>
#include <QVector2D>
#include <QtGlobal>

#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace DubxGpuRender
{
  namespace
  {
    int g_wanted = 0;                 // the setting: 1 = video card
    bool g_automatic = false;         // no setting: the video card only if it is a real one
    bool g_settled = false;           // OpenGL was probed and the decision made
    bool g_proven = false;            // ... and it works
    QString g_remembered;             // failedKey () of the last run: "driver\nreason"
    bool g_failed = false;
    QString g_failure;
    QString g_activeRenderer;

    bool forcedFailure () {return qEnvironmentVariableIsSet ("DUBX_GL_FAIL");}
  }

  QString const& renderKey () {static QString const k {"DubxGpuRender"}; return k;}
  QString const& decodeKey () {static QString const k {"DubxGpuDecode"}; return k;}
  QString const& failedKey () {static QString const k {"DubxGpuRenderFailed"}; return k;}

  bool remoteSession ()
  {
#ifdef Q_OS_WIN
    return GetSystemMetrics (SM_REMOTESESSION) != 0
      || qEnvironmentVariable ("SESSIONNAME").startsWith ("RDP", Qt::CaseInsensitive);
#else
    return false;
#endif
  }

  Probe const& probe ()
  {
    static Probe p;
    static bool done = false;
    if (done) return p;
    done = true;
    if (forcedFailure ())
      {
        p.why = "DUBX_GL_FAIL";
        return p;
      }
    if (!qobject_cast<QGuiApplication *> (QCoreApplication::instance ()))
      {
        p.why = "no GUI";
        return p;
      }
    QOpenGLContext context;
    if (!context.create ())
      {
        p.why = "no OpenGL context";
        return p;
      }
    QOffscreenSurface surface;
    surface.setFormat (context.format ());
    surface.create ();
    if (!surface.isValid () || !context.makeCurrent (&surface))
      {
        p.why = "OpenGL context cannot be made current";
        return p;
      }
    auto * f = context.functions ();
    auto text = [f] (GLenum what) {
      auto const * s = reinterpret_cast<char const *> (f->glGetString (what));
      return s ? QString::fromLatin1 (s) : QString {};
    };
    p.renderer = text (GL_RENDERER);
    p.version = text (GL_VERSION);
    auto const format = context.format ();
    p.ok = context.isOpenGLES () ? format.majorVersion () >= 2
      : format.version () >= qMakePair (2, 1);
    if (!p.ok) p.why = QString {"OpenGL %1"}.arg (p.version);
    auto const r = p.renderer.toLower ();
    for (auto const * soft : {"llvmpipe", "softpipe", "swiftshader", "basic render", "gdi generic",
                              "software rasterizer", "swrast"})
      {
        if (r.contains (QLatin1String {soft})) p.software = true;
      }
    context.doneCurrent ();
    return p;
  }

  int defaultRender ()
  {
    auto const& p = probe ();
    return p.ok && !p.software && !remoteSession () ? 1 : 0;
  }

  QString signature ()
  {
    auto const& p = probe ();
    return p.renderer.isEmpty () && p.version.isEmpty () ? QString {} : p.renderer + " / " + p.version;
  }

  int render ()
  {
    bool ok = false;
    int const forced = qEnvironmentVariableIntValue ("DUBX_GPU_RENDER", &ok);
    if (ok) return forced ? 1 : 0;
    return g_wanted && g_proven && !g_failed ? 1 : 0;
  }

  Notifier * notifier ()
  {
    static Notifier * n = new Notifier {QCoreApplication::instance ()};
    return n;
  }

  void configure (int wanted, bool automatic, QString const& remembered)
  {
    g_wanted = wanted > 0 ? 1 : 0;
    g_automatic = automatic;
    g_remembered = remembered;
    g_settled = false;
    g_proven = false;
    g_failed = false;
    g_failure.clear ();
    if (qEnvironmentVariableIsSet ("DUBX_GPU_RENDER") || (!g_wanted && !g_automatic))
      {
        g_settled = true;             // the processor (or the test switch): nothing to find out
        g_proven = true;
        return;
      }
    // after the first pass of the event loop, when the window is up and the processor has
    // drawn; with a failure remembered there is no hurry at all
    int const delay = g_remembered.isEmpty () ? 300 : 3000;
    QTimer::singleShot (0, notifier (), [delay] {
        QTimer::singleShot (delay, notifier (), [] {settle ();});
      });
  }

  void settle ()
  {
    if (g_settled) return;
    g_settled = true;
    auto const& p = probe ();
    if (!g_remembered.isEmpty ())
      {
        int const split = g_remembered.indexOf ('\n');
        if (split >= 0 && g_remembered.left (split) == signature ())
          {
            g_failed = true;          // the same driver as when it failed: not tried again
            g_failure = g_remembered.mid (split + 1);
            return;
          }
        g_remembered.clear ();        // another driver: forget and try
        Q_EMIT notifier ()->failureRemembered (QString {});
      }
    if (g_automatic) g_wanted = p.ok && !p.software && !remoteSession () ? 1 : 0;
    if (g_wanted && !p.ok) reportFailure (p.why);
    g_proven = p.ok;
    Q_EMIT notifier ()->renderChanged (render ());
  }

  void setRender (int value)
  {
    g_wanted = value > 0 ? 1 : 0;
    g_automatic = false;
    g_failed = false;
    g_failure.clear ();
    if (!g_remembered.isEmpty ())
      {
        g_remembered.clear ();
        Q_EMIT notifier ()->failureRemembered (QString {});
      }
    g_settled = false;
    g_proven = false;
    if (g_wanted) settle ();
    else
      {
        g_settled = true;
        Q_EMIT notifier ()->renderChanged (render ());
      }
  }

  void reportFailure (QString const& why)
  {
    if (!g_failed)
      {
        qWarning ("DUBX: OpenGL waterfall failed (%s); the processor draws it from now on",
                  qPrintable (why));
        g_remembered = signature () + '\n' + why;
        Q_EMIT notifier ()->failureRemembered (g_remembered);
      }
    g_failed = true;
    g_failure = why;
  }

  bool failed () {return g_failed;}
  QString failure () {return g_failure;}
  void setActiveRenderer (QString const& r) {g_activeRenderer = r;}
  QString activeRenderer () {return g_activeRenderer;}
}

namespace
{
  // logical waterfall pixel -> ring texel; RGB32 is B,G,R,A in memory (little endian), sent
  // as RGBA bytes and put right in the shader
  char const * const vertexShader =
    "attribute vec2 aPos;\n"
    "uniform vec2 uView;\n"
    "uniform vec2 uOrigin;\n"
    "varying vec2 vPos;\n"
    "void main () {\n"
    "  vPos = aPos - uOrigin;\n"
    "  gl_Position = vec4 (aPos.x*2.0/uView.x - 1.0, 1.0 - aPos.y*2.0/uView.y, 0.0, 1.0);\n"
    "}\n";
  char const * const fragmentShader =
    "#ifdef GL_ES\n"
    "precision highp float;\n"
    "#endif\n"
    "uniform sampler2D uTex;\n"
    "uniform vec2 uTexSize;\n"
    "uniform float uHead;\n"
    "varying vec2 vPos;\n"
    "void main () {\n"
    "  float col = floor (vPos.x);\n"
    "  float row = mod (floor (vPos.y) + uHead, uTexSize.y);\n"
    "  vec4 t = texture2D (uTex, vec2 ((col + 0.5)/uTexSize.x, (row + 0.5)/uTexSize.y));\n"
    "  gl_FragColor = vec4 (t.b, t.g, t.r, 1.0);\n"
    "}\n";
}

PlotterGLView::PlotterGLView (QWidget * parent)
  : QOpenGLWidget {parent}
{
  setObjectName ("plotterGLView");
  setAttribute (Qt::WA_TransparentForMouseEvents);
  setFocusPolicy (Qt::NoFocus);
  auto format = QSurfaceFormat::defaultFormat ();
  format.setSamples (qEnvironmentVariableIsSet ("DUBX_GL_SAMPLES") ? qEnvironmentVariableIntValue ("DUBX_GL_SAMPLES") : 4);
  setFormat (format);
}

PlotterGLView::~PlotterGLView ()
{
  QObject::disconnect (m_contextConnection);
  if (context ())
    {
      makeCurrent ();
      releaseGL ();
      doneCurrent ();
    }
}

void PlotterGLView::releaseGL ()
{
  if (m_texture && QOpenGLContext::currentContext ()) glDeleteTextures (1, &m_texture);
  m_texture = 0;
  m_texSize = {};
  delete m_program;
  m_program = nullptr;
}

void PlotterGLView::fail (QString const& why)
{
  m_ok = false;
  if (m_failed) return;
  m_failed = true;
  // not from inside initializeGL/paintGL: the owner deletes this view
  QTimer::singleShot (0, this, [this, why] {Q_EMIT failed (why);});
}

void PlotterGLView::showEvent (QShowEvent * e)
{
  QOpenGLWidget::showEvent (e);
  // a context that could not be made leaves the view uninitialised and black
  QTimer::singleShot (2500, this, [this] {
      if (isVisible () && !isValid () && !m_failed) fail ("no OpenGL context for the view");
    });
}

void PlotterGLView::initializeGL ()
{
  // a new context (first show, or after the plotter moved to another window)
  m_texture = 0;
  m_texSize = {};
  delete m_program;
  m_program = nullptr;
  m_ok = false;
  if (qEnvironmentVariableIsSet ("DUBX_GL_FAIL")) {fail ("DUBX_GL_FAIL is set"); return;}
  auto * ctx = context ();
  if (!ctx || !ctx->isValid ()) {fail ("no OpenGL context"); return;}
  initializeOpenGLFunctions ();
  m_functionsReady = true;
  auto const format = ctx->format ();
  bool const versionOk = ctx->isOpenGLES () ? format.majorVersion () >= 2
    : format.version () >= qMakePair (2, 1);
  auto const * renderer = reinterpret_cast<char const *> (glGetString (GL_RENDERER));
  auto const * version = reinterpret_cast<char const *> (glGetString (GL_VERSION));
  if (!versionOk)
    {
      fail (QString {"OpenGL %1 is too old"}.arg (version ? version : "?"));
      return;
    }
  QObject::disconnect (m_contextConnection);
  m_contextConnection = QObject::connect (ctx, &QOpenGLContext::aboutToBeDestroyed, this, [this] {
      makeCurrent ();
      releaseGL ();
      doneCurrent ();
    });
  m_program = new QOpenGLShaderProgram;
  if (!m_program->addShaderFromSourceCode (QOpenGLShader::Vertex, vertexShader)
      || !m_program->addShaderFromSourceCode (QOpenGLShader::Fragment, fragmentShader))
    {
      fail ("shader: " + m_program->log ());
      return;
    }
  m_program->bindAttributeLocation ("aPos", 0);
  if (!m_program->link ())
    {
      fail ("shader link: " + m_program->log ());
      return;
    }
  glGetIntegerv (GL_MAX_TEXTURE_SIZE, &m_maxTexture);
  DubxGpuRender::setActiveRenderer (QString::fromLatin1 (renderer ? renderer : ""));
  m_ok = true;
}

void PlotterGLView::paintGL ()
{
  if (!m_ok || !m_paint)
    {
      if (!m_functionsReady) return;
      glClearColor (0.f, 0.f, 0.f, 1.f);
      glClear (GL_COLOR_BUFFER_BIT);
      return;
    }
  QPainter painter {this};
  m_paint (painter);
}

void PlotterGLView::drawRing (QPainter& painter, QImage const& ring, int head, QVector<int>& dirty,
                              bool& allDirty, QRect const& target)
{
  if (!m_ok || ring.isNull () || target.isEmpty ()) return;
  if (ring.width () > m_maxTexture || ring.height () > m_maxTexture)
    {
      fail (QString {"waterfall %1 x %2 is over the texture limit %3"}
            .arg (ring.width ()).arg (ring.height ()).arg (m_maxTexture));
      return;
    }
  painter.beginNativePainting ();
  glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
  glActiveTexture (GL_TEXTURE0);
  if (!m_texture || m_texSize != ring.size ())
    {
      if (!m_texture) glGenTextures (1, &m_texture);
      glBindTexture (GL_TEXTURE_2D, m_texture);
      glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA, ring.width (), ring.height (), 0, GL_RGBA,
                    GL_UNSIGNED_BYTE, ring.constBits ());
      m_texSize = ring.size ();
      allDirty = false;
      dirty.clear ();
    }
  else
    {
      glBindTexture (GL_TEXTURE_2D, m_texture);
      if (allDirty || dirty.size () > ring.height ()/2)
        {
          glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, ring.width (), ring.height (), GL_RGBA,
                           GL_UNSIGNED_BYTE, ring.constBits ());
        }
      else if (!dirty.isEmpty ())
        {
          // one glTexSubImage2D per run of neighbouring rows (usually a single new row)
          std::sort (dirty.begin (), dirty.end ());
          int i = 0;
          while (i < dirty.size ())
            {
              int const first = dirty[i];
              int last = first;
              while (++i < dirty.size () && dirty[i] <= last + 1) last = qMax (last, dirty[i]);
              if (first < 0 || last >= ring.height ()) continue;
              glTexSubImage2D (GL_TEXTURE_2D, 0, 0, first, ring.width (), last - first + 1, GL_RGBA,
                               GL_UNSIGNED_BYTE, ring.constScanLine (first));
            }
        }
      allDirty = false;
      dirty.clear ();
    }

  qreal const dpr = devicePixelRatioF ();
  QSize const device = size () * dpr;
  glViewport (0, 0, device.width (), device.height ());
  glDisable (GL_SCISSOR_TEST);
  glDisable (GL_BLEND);
  glDisable (GL_DEPTH_TEST);
  glDisable (GL_STENCIL_TEST);
  glBindBuffer (GL_ARRAY_BUFFER, 0);
  m_program->bind ();
  m_program->setUniformValue ("uView", QVector2D (float (width ()), float (height ())));
  m_program->setUniformValue ("uOrigin", QVector2D (float (target.x ()), float (target.y ())));
  m_program->setUniformValue ("uTexSize", QVector2D (float (ring.width ()), float (ring.height ())));
  m_program->setUniformValue ("uHead", float (head));
  m_program->setUniformValue ("uTex", 0);
  GLfloat const x0 = target.x (), y0 = target.y ();
  GLfloat const x1 = target.x () + target.width (), y1 = target.y () + target.height ();
  GLfloat const corners[] = {x0, y0, x1, y0, x0, y1, x1, y1};
  m_program->enableAttributeArray (0);
  m_program->setAttributeArray (0, GL_FLOAT, corners, 2);
  glDrawArrays (GL_TRIANGLE_STRIP, 0, 4);
  m_program->disableAttributeArray (0);
  m_program->release ();
  glBindTexture (GL_TEXTURE_2D, 0);
  painter.endNativePainting ();
  if (glGetError () == GL_OUT_OF_MEMORY) fail ("out of video memory");
}
