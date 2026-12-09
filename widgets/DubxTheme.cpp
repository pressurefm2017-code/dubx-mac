#include "DubxTheme.hpp"

#include <cmath>

#include <QAbstractButton>
#include <QApplication>
#include <QFontDatabase>
#include <QFontInfo>
#include <QHash>
#include <QPalette>
#include <QPointer>
#include <QRegularExpression>
#include <QStyle>
#include <QStyleFactory>
#include <QVariantMap>
#include <QWidget>

#include "DubxStyle.hpp"

namespace DubxTheme
{
namespace
{
  Look g_look {Look::Classic};
  bool g_animations {true};
  QPointer<QStyle> g_classicStyle;

  char const * const legacyProperty = "dubxLegacySheet";
  char const * const tintsProperty = "dubxTints";

  QColor mix (QColor const& a, QColor const& b, qreal t)
  {
    return QColor::fromRgbF (a.redF () + (b.redF () - a.redF ()) * t,
                             a.greenF () + (b.greenF () - a.greenF ()) * t,
                             a.blueF () + (b.blueF () - a.blueF ()) * t);
  }

  // the colours derived from the others, so that their contrast holds by construction
  void deriveTexts (Colors& c)
  {
    // a disabled control lies on the panel or on the window ground: present and readable,
    // plainly weaker than the muted captions (about 5.9) and far from the text (15 .. 18)
    c.disabled = legible (c.faint, c.bg, c.panel, 4.3);
    c.rxText = legible (c.rx, c.raised, c.bg, 4.6);
    c.txText = legible (c.tx, c.raised, c.bg, 4.6);
    c.okText = legible (c.ok, c.raised, c.bg, 4.6);
    c.warnText = legible (c.warn, c.raised, c.bg, 4.6);
  }

  Colors makeDark ()
  {
    Colors c;
    c.bg = QColor {0x0E, 0x11, 0x16};
    c.panel = QColor {0x15, 0x1A, 0x21};
    c.raised = QColor {0x1F, 0x26, 0x30};
    c.raisedHover = QColor {0x2A, 0x34, 0x42};
    c.border = QColor {0x2A, 0x33, 0x40};
    c.borderStrong = QColor {0x3A, 0x46, 0x58};
    c.text = QColor {0xE6, 0xED, 0xF3};
    c.muted = QColor {0x8B, 0x98, 0xA9};
    c.faint = QColor {0x5B, 0x68, 0x78};
    c.rx = QColor {0x3D, 0xD6, 0xF5};
    c.tx = QColor {0xFF, 0x5A, 0x5F};
    c.ok = QColor {0x3F, 0xD0, 0x7F};
    c.warn = QColor {0xFF, 0xB5, 0x47};
    c.info = QColor {0x3D, 0xD6, 0xF5};
    c.spectrumBg0 = QColor {0x12, 0x1C, 0x30};
    c.spectrumBg1 = QColor {0x05, 0x07, 0x0C};
    c.grid = QColor {255, 255, 255, 30};
    deriveTexts (c);
    return c;
  }

  Colors makeLight ()
  {
    Colors c;
    c.bg = QColor {0xF3, 0xF5, 0xF8};
    c.panel = QColor {0xFF, 0xFF, 0xFF};
    c.raised = QColor {0xEC, 0xEF, 0xF4};
    c.raisedHover = QColor {0xE0, 0xE6, 0xEE};
    c.border = QColor {0xD3, 0xD9, 0xE2};
    c.borderStrong = QColor {0xB4, 0xBE, 0xCB};
    c.text = QColor {0x12, 0x16, 0x1C};
    c.muted = QColor {0x5A, 0x66, 0x76};
    c.faint = QColor {0x8A, 0x95, 0xA4};
    c.rx = QColor {0x08, 0x91, 0xB5};
    c.tx = QColor {0xE0, 0x3E, 0x44};
    c.ok = QColor {0x1E, 0x9A, 0x55};
    c.warn = QColor {0xB8, 0x72, 0x00};
    c.info = QColor {0x08, 0x91, 0xB5};
    c.spectrumBg0 = QColor {0x12, 0x1C, 0x30};   // the plots stay dark: weak signals need it
    c.spectrumBg1 = QColor {0x05, 0x07, 0x0C};
    c.grid = QColor {255, 255, 255, 30};
    deriveTexts (c);
    return c;
  }

  QString css (QColor const& c)
  {
    if (c.alpha () == 255) return c.name ();
    return QString {"rgba(%1, %2, %3, %4)"}.arg (c.red ()).arg (c.green ()).arg (c.blue ())
      .arg (c.alpha ());
  }

  // A legacy colour as written in a sheet: #rgb, #rrggbb, rgb(...), a name, or palette(...).
  QColor parseColour (QString value)
  {
    value = value.trimmed ();
    if (value.startsWith ("palette", Qt::CaseInsensitive)) return {};
    QRegularExpression const rgb {R"(rgba?\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+))"};
    auto const m = rgb.match (value);
    if (m.hasMatch ()) return QColor {m.captured (1).toInt (), m.captured (2).toInt (), m.captured (3).toInt ()};
    auto const word = value.section (QRegularExpression {R"([\s;])"}, 0, 0, QString::SectionSkipEmpty);
    QColor c {word};
    return c.isValid () ? c : QColor {};
  }

  bool neutral (QColor const& c)
  {
    if (!c.isValid ()) return true;
    auto const hsv = c.toHsv ();
    return hsv.saturationF () < 0.28 || hsv.valueF () < 0.2;
  }

  struct Rule
  {
    QString selector;
    QList<QPair<QString, QString>> decls;   // property, value
  };

  QList<Rule> parseSheet (QString const& sheet)
  {
    QList<Rule> rules;
    if (!sheet.contains ('{'))
      {
        Rule r;
        for (auto const& d : sheet.split (';', Qt::SkipEmptyParts))
          {
            auto const colon = d.indexOf (':');
            if (colon > 0) r.decls << qMakePair (d.left (colon).trimmed ().toLower (), d.mid (colon + 1).trimmed ());
          }
        rules << r;
        return rules;
      }
    int pos = 0;
    while (pos < sheet.size ())
      {
        auto const open = sheet.indexOf ('{', pos);
        if (open < 0) break;
        auto const close = sheet.indexOf ('}', open);
        if (close < 0) break;
        Rule r;
        r.selector = sheet.mid (pos, open - pos).trimmed ();
        for (auto const& d : sheet.mid (open + 1, close - open - 1).split (';', Qt::SkipEmptyParts))
          {
            auto const colon = d.indexOf (':');
            if (colon > 0) r.decls << qMakePair (d.left (colon).trimmed ().toLower (), d.mid (colon + 1).trimmed ());
          }
        rules << r;
        pos = close + 1;
      }
    return rules;
  }

  QString const& backgroundKey (QString const& p)
  {
    static QString const empty;
    return p == "background-color" || p == "background" ? p : empty;
  }

  bool isButton (QWidget * w)
  {
    return qobject_cast<QAbstractButton *> (w)
      && !w->inherits ("QCheckBox") && !w->inherits ("QRadioButton");
  }

  // The condition of a rule on a button, as the style reads it back (DubxStyle::tintOf).
  QString buttonCondition (QString const& selector)
  {
    QRegularExpression const state {R"(\[wsjtxState\s*=\s*\"?([A-Za-z]+)\"?\])"};
    auto const m = state.match (selector);
    if (m.hasMatch ()) return "state:" + m.captured (1);
    if (selector.contains (":checked")) return "checked";
    if (selector.contains (":pressed") || selector.contains (":hover")
        || selector.contains (":focus") || selector.contains (":disabled")) return {};
    return "base";
  }

  QString translateForWidget (QWidget * w, QString const& legacy)
  {
    auto const name = w->objectName ();
    auto const& c = colors ();
    if (name == "labDialFreq" || name == "labUTC")
      {
        // the big readouts: theme text on the panel, red when out of band
        return QString {"QLabel {color: %1; background-color: transparent; border: none; padding: 0 4px;}"
                        "QLabel[oob=\"true\"] {color: %2; background-color: %3; border-radius: 6px;}"}
          .arg (css (name == "labDialFreq" ? c.rxText : c.text), css (tintText (c.tx)), css (tintBackground (c.tx, true)));
      }
    if (name == "readFreq") return {};

    auto const rules = parseSheet (legacy);
    bool anyColour = false;
    for (auto const& r : rules)
      for (auto const& d : r.decls)
        if (d.first.contains ("color") || !backgroundKey (d.first).isEmpty ()) anyColour = true;
    if (!anyColour) return legacy;          // fonts, margins: as they are

    if (isButton (w))
      {
        QVariantMap tints;
        for (auto const& r : rules)
          {
            auto const cond = buttonCondition (r.selector);
            if (cond.isEmpty ()) continue;
            for (auto const& d : r.decls)
              if (!backgroundKey (d.first).isEmpty ())
                {
                  auto const legacyColour = parseColour (d.second);
                  if (!neutral (legacyColour)) tints[cond] = tintFor (legacyColour);
                }
          }
        w->setProperty (tintsProperty, tints);
        return {};
      }

    QString out;
    for (auto const& r : rules)
      {
        QColor bg, fg;
        bool whiteText = false;
        QStringList kept;
        for (auto const& d : r.decls)
          {
            if (!backgroundKey (d.first).isEmpty ()) bg = parseColour (d.second);
            else if (d.first == "color")
              {
                fg = parseColour (d.second);
                whiteText = fg.isValid () && fg.lightnessF () > 0.9;
              }
            else if (d.first.startsWith ("border") || d.first == "outline") continue;
            else kept << d.first + ": " + d.second;
          }
        bool const chunk = r.selector.contains ("::chunk");
        if (!neutral (bg))
          {
            auto const accent = tintFor (bg);
            if (chunk)
              {
                kept << "background-color: " + css (accent) << "border-radius: 3px";
              }
            else
              {
                kept << "background-color: " + css (tintBackground (accent, whiteText))
                     << "color: " + css (tintText (accent))
                     << "border: 1px solid " + css (tintBorder (accent))
                     << "border-radius: 5px";
              }
          }
        else if (!neutral (fg))
          {
            kept << "color: " + css (tintText (tintFor (fg)));
          }
        if (kept.isEmpty ()) continue;
        out += (r.selector.isEmpty () ? QString {} : r.selector + " ") + "{" + kept.join ("; ") + ";}\n";
      }
    if (!out.isEmpty () && rules.size () == 1 && rules.front ().selector.isEmpty ())
      {
        // bare declarations: keep them bare so that they apply to the widget itself
        out = out.mid (1, out.size () - 3);
      }
    return out;
  }

  void applyTranslated (QWidget * w, QString const& legacy)
  {
    if (!modern ())
      {
        w->setProperty (tintsProperty, QVariant {});
        if (w->styleSheet () != legacy) w->setStyleSheet (legacy);
        return;
      }
    auto const before = w->property (tintsProperty);
    w->setProperty (tintsProperty, QVariant {});
    auto const sheet = translateForWidget (w, legacy);
    if (w->styleSheet () != sheet) w->setStyleSheet (sheet);
    if (w->property (tintsProperty) != before) w->update ();
  }
}

QString const& lookKey () {static QString const k {"DubxLook"}; return k;}
QString const& animationsKey () {static QString const k {"DubxAnimations"}; return k;}
QString const& waterfallKey () {static QString const k {"DubxWaterfall"}; return k;}

Look look () {return g_look;}
bool modern () {return g_look != Look::Classic;}
bool dark () {return g_look == Look::Dark;}

Look lookFromString (QString const& s)
{
  if (s == "light") return Look::Light;
  if (s == "classic") return Look::Classic;
  return Look::Dark;
}

QString lookToString (Look l)
{
  switch (l)
    {
    case Look::Light: return "light";
    case Look::Classic: return "classic";
    default: return "dark";
    }
}

bool animations ()
{
  static bool const remote = qEnvironmentVariableIsSet ("DUBX_NO_ANIMATIONS")
#ifdef Q_OS_WIN
    || qEnvironmentVariable ("SESSIONNAME").startsWith ("RDP", Qt::CaseInsensitive)
#endif
    ;
  return g_animations && !remote && modern ();
}

void setAnimations (bool on) {g_animations = on;}

Colors const& colorsFor (Look l)
{
  static Colors const dark = makeDark ();
  static Colors const light = makeLight ();
  return l == Look::Light ? light : dark;
}

Colors const& colors ()
{
  return colorsFor (g_look);
}

QColor tintFor (QColor const& legacy)
{
  auto const& c = colors ();
  if (!legacy.isValid ()) return c.rx;
  int h = legacy.toHsv ().hue ();
  if (h < 0) return c.rx;
  struct Anchor {int hue; QColor colour;};
  bool const lightLook = g_look == Look::Light;
  Anchor const anchors[] = {
    {0, c.tx},                                              // red: transmit, alarms
    {28, lightLook ? QColor {0xD9, 0x6A, 0x10} : QColor {0xFF, 0x9F, 0x43}},   // orange
    {52, c.warn},                                           // yellow: warnings
    {90, lightLook ? QColor {0x5E, 0x9E, 0x10} : QColor {0xA3, 0xE6, 0x35}},   // lime
    {125, c.ok},                                            // green: monitor, CQ
    {182, c.rx},                                            // cyan: receive, info
    {222, lightLook ? QColor {0x3B, 0x6E, 0xE8} : QColor {0x6B, 0x9B, 0xFF}},  // blue
    {268, lightLook ? QColor {0x84, 0x5E, 0xE0} : QColor {0xB4, 0x8C, 0xFF}},  // violet
    {310, lightLook ? QColor {0xD0, 0x3C, 0x9E} : QColor {0xFF, 0x6E, 0xC7}},  // pink
    {336, lightLook ? QColor {0xD9, 0x3B, 0x6A} : QColor {0xFF, 0x6F, 0x91}},  // rose
    {360, c.tx},
  };
  Anchor const * best = &anchors[0];
  int bestDistance = 1000;
  for (auto const& a : anchors)
    {
      auto const d = std::abs (a.hue - h);
      if (d < bestDistance) {bestDistance = d; best = &a;}
    }
  return best->colour;
}

QColor tintBackground (QColor const& accent, bool strong)
{
  auto const& c = colors ();
  if (g_look == Look::Light) return mix (c.panel, accent, strong ? 0.30 : 0.16);
  return mix (c.panel, accent, strong ? 0.36 : 0.20);
}

QColor tintText (QColor const& accent)
{
  // on the accent's own tint, weak or strong, with a reserve for the hover and pulse shades
  static QHash<quint64, QColor> cache;
  auto const key = (quint64 (accent.rgba ()) << 2) | quint64 (g_look);
  auto const it = cache.constFind (key);
  if (it != cache.constEnd ()) return *it;
  auto const start = g_look == Look::Light ? accent.darker (135) : mix (accent, QColor {Qt::white}, 0.35);
  auto const text = legible (start, tintBackground (accent, true), tintBackground (accent, false), 4.9);
  if (cache.size () > 256) cache.clear ();
  cache.insert (key, text);
  return text;
}

qreal contrast (QColor const& a, QColor const& b)
{
  auto const luminance = [] (QColor const& c) {
    auto const channel = [] (qreal v) {
      return v <= 0.03928 ? v / 12.92 : std::pow ((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel (c.redF ()) + 0.7152 * channel (c.greenF ()) + 0.0722 * channel (c.blueF ());
  };
  auto const la = luminance (a);
  auto const lb = luminance (b);
  return (qMax (la, lb) + 0.05) / (qMin (la, lb) + 0.05);
}

QColor legible (QColor const& foreground, QColor const& ground, QColor const& ground2, qreal ratio)
{
  auto const worst = [&] (QColor const& c) {return qMin (contrast (c, ground), contrast (c, ground2));};
  if (worst (foreground) >= ratio) return foreground;
  QColor const white {Qt::white};
  QColor const black {Qt::black};
  auto const pole = worst (white) >= worst (black) ? white : black;
  qreal lo = 0.;
  qreal hi = 1.;
  for (int i = 0; i < 14; ++i)
    {
      auto const mid = (lo + hi) / 2.;
      if (worst (mix (foreground, pole, mid)) >= ratio) hi = mid; else lo = mid;
    }
  auto result = mix (foreground, pole, hi);
  // the channels are rounded to 8 bits: one more small step when that cost the ratio
  for (int i = 0; i < 8 && worst (result) < ratio && result != pole; ++i) result = mix (result, pole, 0.04);
  return result;
}

QFont scaledFont (QFont const& font, qreal factor, qreal minimumPointSize)
{
  QFont f {font};
  if (font.pointSizeF () > 0.)
    {
      f.setPointSizeF (qMax (minimumPointSize, font.pointSizeF () * factor));
    }
  else if (font.pixelSize () > 0)
    {
      // a pixel-sized font stays pixel-sized; the floor is the same size at 96 dpi
      f.setPixelSize (qMax (qRound (minimumPointSize * 96. / 72.), qRound (font.pixelSize () * factor)));
    }
  return f;
}

QColor tintBorder (QColor const& accent)
{
  if (g_look == Look::Light) return accent;
  return mix (colors ().panel, accent, 0.75);
}

QFont monoFont (int pointSize)
{
  QFont f;
  for (auto const& family : {QStringLiteral ("Cascadia Mono"), QStringLiteral ("JetBrains Mono"),
                             QStringLiteral ("Consolas"), QStringLiteral ("DejaVu Sans Mono")})
    {
      if (QFontDatabase {}.families ().contains (family))
        {
          f.setFamily (family);
          break;
        }
    }
  f.setStyleHint (QFont::Monospace);
  f.setFixedPitch (true);
  if (pointSize > 0) f.setPointSize (pointSize);
  return f;
}

void install (QApplication& app, Look l, QFont const&)
{
  if (!g_classicStyle && !modern ())
    {
      g_classicStyle = app.style ();
    }
  g_look = l;
  if (modern ())
    {
      if (!qobject_cast<DubxStyle *> (app.style ())) app.setStyle (new DubxStyle);
      auto const& c = colors ();
      QPalette p;
      p.setColor (QPalette::Window, c.bg);
      p.setColor (QPalette::WindowText, c.text);
      p.setColor (QPalette::Base, g_look == Look::Light ? c.panel : QColor {0x11, 0x16, 0x1C});
      p.setColor (QPalette::AlternateBase, c.panel);
      p.setColor (QPalette::ToolTipBase, c.raised);
      p.setColor (QPalette::ToolTipText, c.text);
      p.setColor (QPalette::Text, c.text);
      p.setColor (QPalette::Button, c.raised);
      p.setColor (QPalette::ButtonText, c.text);
      p.setColor (QPalette::BrightText, c.tx);
      p.setColor (QPalette::Light, c.raisedHover);
      p.setColor (QPalette::Midlight, c.raised);
      p.setColor (QPalette::Mid, c.border);
      p.setColor (QPalette::Dark, c.bg);
      p.setColor (QPalette::Shadow, Qt::black);
      p.setColor (QPalette::Highlight, g_look == Look::Light ? c.rx : QColor {0x1F, 0x6F, 0x86});
      p.setColor (QPalette::HighlightedText, g_look == Look::Light ? QColor {Qt::white} : c.text);
      p.setColor (QPalette::Link, c.rx);
      p.setColor (QPalette::PlaceholderText, c.disabled);
      for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor (QPalette::Disabled, role, c.disabled);
      p.setColor (QPalette::Disabled, QPalette::Button, c.panel);
      p.setColor (QPalette::Disabled, QPalette::Base, c.panel);
      app.setPalette (p);
    }
  else
    {
      if (g_classicStyle && app.style () != g_classicStyle)
        {
          // QApplication owns and deletes the old style; recreate the platform one
          app.setStyle (QStyleFactory::create (g_classicStyle->objectName ()));
          g_classicStyle = app.style ();
        }
      app.setPalette (app.style ()->standardPalette ());
    }
}

QString modernStyleSheet (QFont const& font)
{
  auto const& c = colors ();
  bool const light = g_look == Look::Light;
  auto const base = light ? c.panel : QColor {0x11, 0x16, 0x1C};
  auto const mono = monoFont ().family ();
  QString s;
  s += QString {
    "QMainWindow, QDialog {background-color: %1;}\n"
    "QToolTip {background-color: %2; color: %3; border: 1px solid %4; border-radius: 6px; padding: 5px 8px;}\n"
    "QMenuBar {background-color: %1; color: %3; border-bottom: 1px solid %4;}\n"
    "QMenuBar::item {padding: 5px 10px; border-radius: 6px; background: transparent;}\n"
    "QMenuBar::item:selected {background-color: %2;}\n"
    "QMenu {background-color: %5; color: %3; border: 1px solid %6; border-radius: 10px; padding: 6px;}\n"
    "QMenu::item {padding: 6px 26px 6px 28px; border-radius: 6px;}\n"
    "QMenu::item:selected {background-color: %7;}\n"
    "QMenu::item:disabled {color: %8;}\n"
    "QMenu::separator {height: 1px; background: %4; margin: 6px 6px;}\n"
    "QMenu::section {color: %9; padding: 6px 10px 2px 10px;}\n"}
    .arg (css (c.bg), css (c.raised), css (c.text), css (c.border),
          css (light ? c.panel : QColor {0x1A, 0x20, 0x29}), css (c.borderStrong),
          css (tintBackground (c.rx)), css (c.disabled), css (c.muted));
  s += QString {
    "QLineEdit, QPlainTextEdit, QTextEdit, QTextBrowser, QListView, QTreeView, QTableView, QAbstractSpinBox, QComboBox, QDateTimeEdit {"
    " background-color: %1; color: %2; border: 1px solid %3; border-radius: 7px; selection-background-color: %4; selection-color: %2;}\n"
    "QLineEdit, QAbstractSpinBox, QComboBox {padding: 3px 7px; min-height: 22px;}\n"
    "QLineEdit:hover, QAbstractSpinBox:hover, QComboBox:hover {border-color: %5;}\n"
    "QLineEdit:focus, QAbstractSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus, QTextEdit:focus {border-color: %6;}\n"
    // a disabled field keeps its outline (a little stronger: its ground no longer sets it off)
    "QLineEdit:disabled, QAbstractSpinBox:disabled, QComboBox:disabled {color: %7; background-color: %8; border-color: %10;}\n"
    "QAbstractSpinBox QLineEdit {padding: 0px; border: none; background: transparent; min-height: 0px;}\n"   // the box's own padding is enough
    // the arrows: the sheet keeps the buttons' places and draws nothing there; DubxStyle paints
    // the chevrons over the control (a sheet's border triangles do not render as triangles)
    "QAbstractSpinBox::up-button, QAbstractSpinBox::down-button {subcontrol-origin: border; width: 20px; border: none; background: transparent;}\n"
    "QAbstractSpinBox::up-button {subcontrol-position: top right;}\n"
    "QAbstractSpinBox::down-button {subcontrol-position: bottom right;}\n"
    "QAbstractSpinBox::up-arrow, QAbstractSpinBox::down-arrow {image: none; width: 0px; height: 0px;}\n"
    "QComboBox::drop-down {subcontrol-origin: border; subcontrol-position: center right; border: none; background: transparent; width: 24px;}\n"
    "QComboBox::down-arrow {image: none; width: 0px; height: 0px;}\n"
    "QComboBox QAbstractItemView {background-color: %9; border: 1px solid %5; border-radius: 8px; padding: 4px; outline: none;}\n"}
    .arg (css (base), css (c.text), css (c.border), css (tintBackground (c.rx, true)),
          css (c.borderStrong), css (c.rx), css (c.disabled), css (light ? c.raised : c.panel))
    .arg (css (light ? c.panel : QColor {0x1A, 0x20, 0x29}))
    .arg (css (mix (c.border, c.borderStrong, .5)));
  s += QString {
    "QScrollBar:vertical {background: transparent; width: 10px; margin: 2px;}\n"
    "QScrollBar:horizontal {background: transparent; height: 10px; margin: 2px;}\n"
    "QScrollBar::handle {background: %1; border-radius: 3px; min-height: 28px; min-width: 28px;}\n"
    "QScrollBar::handle:hover {background: %2;}\n"
    "QScrollBar::add-line, QScrollBar::sub-line {width: 0; height: 0;}\n"
    "QScrollBar::add-page, QScrollBar::sub-page {background: transparent;}\n"
    "QTabWidget::pane {border: 1px solid %3; border-radius: 8px; top: -1px; background: %4;}\n"
    "QTabBar::tab {background: transparent; color: %5; padding: 5px 12px; margin: 2px; border-radius: 12px;}\n"
    "QTabBar::tab:selected {background: %6; color: %7;}\n"
    "QTabBar::tab:hover:!selected {color: %7;}\n"
    "QGroupBox {border: 1px solid %3; border-radius: 8px; margin-top: 14px; padding-top: 6px;}\n"
    "QGroupBox::title {subcontrol-origin: margin; left: 10px; padding: 0 4px; color: %5;}\n"
    "QSplitter::handle {background: transparent;}\n"
    "QSplitter::handle:hover {background: %3;}\n"
    "QProgressBar {background-color: %6; border: none; border-radius: 5px; color: %7; text-align: center; min-height: 14px;}\n"
    "QProgressBar::chunk {background-color: %8; border-radius: 5px;}\n"
    "QStatusBar {background-color: %9; border-top: 1px solid %3;}\n"
    "QStatusBar::item {border: none;}\n"
    "QStatusBar QLabel {padding: 2px 10px; border-radius: 6px;}\n"
    "QHeaderView::section {background-color: %4; color: %5; border: none; border-bottom: 1px solid %3; padding: 4px 6px;}\n"
    "QDockWidget {color: %5;}\n"}
    .arg (css (c.borderStrong), css (c.muted), css (c.border), css (c.panel), css (c.muted),
          css (c.raised), css (c.text), css (c.rx), css (light ? c.panel : QColor {0x0A, 0x0D, 0x11}));
  // the decode panes and their headings
  s += QString {
    "/* mono: %1 */\n"
    "DisplayText {background-color: %2; border: none; border-radius: 0;}\n"
    "QLabel#lh_decodes_title_label, QLabel#rh_decodes_title_label {font-weight: 600; color: %3; padding: 8px 12px 4px 12px;}\n"
    "QLabel#lh_decodes_headings_label, QLabel#rh_decodes_headings_label {background-color: %2; color: %4;"
    " border-bottom: 1px solid %5; padding: 2px 0 4px 0;}\n"
    "QWidget[dubxCard=\"true\"] {background-color: %2; border: 1px solid %5; border-radius: 10px;}\n"
    "QWidget#dubxHeader, QWidget#dubxStatus {background-color: %6;}\n"
    "QLabel[dubxRole=\"caption\"] {color: %4; font-size: %7pt;}\n"
    "QFrame#dubxSeparator {background-color: %5; border: none; margin: 4px 0;}\n"
    "QLabel[dubxRole=\"cardTitle\"] {color: %3; font-weight: 600;}\n"
    "QFrame#dubxMorePanel {background-color: %2; border: 1px solid %5;}\n"}
    .arg (mono, css (c.panel), css (c.text), css (c.muted), css (c.border),
          css (light ? c.panel : QColor {0x0A, 0x0D, 0x11}))
    .arg (qMax (7, QFontInfo {font}.pointSize () - 2));
  return s;
}

void setSheet (QWidget * w, QString const& legacy)
{
  if (!w) return;
  auto const previous = w->property (legacyProperty);
  if (previous.isValid () && previous.toString () == legacy
      && w->property ("dubxLook").toInt () == static_cast<int> (g_look)) return;
  w->setProperty (legacyProperty, legacy);
  w->setProperty ("dubxLook", static_cast<int> (g_look));
  applyTranslated (w, legacy);
}

void refreshSheets (QWidget * root)
{
  if (!root) return;
  QList<QWidget *> widgets = root->findChildren<QWidget *> ();
  widgets.prepend (root);
  for (auto * w : widgets)
    {
      auto const legacy = w->property (legacyProperty);
      if (!legacy.isValid ()) continue;
      w->setProperty ("dubxLook", static_cast<int> (g_look));
      applyTranslated (w, legacy.toString ());
    }
}

void adoptDesignerSheets (QWidget * root)
{
  if (!root) return;
  for (auto * w : root->findChildren<QWidget *> ())
    {
      if (w->property (legacyProperty).isValid () || w->styleSheet ().isEmpty ()) continue;
      setSheet (w, w->styleSheet ());
    }
}
}
