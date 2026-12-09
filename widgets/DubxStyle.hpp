#ifndef DUBX_STYLE_HPP_
#define DUBX_STYLE_HPP_

#include <QHash>
#include <QPointer>
#include <QProxyStyle>
#include <QSet>

class QTimer;
class QStyleOptionButton;
class QVariantAnimation;
class QWidget;

// Fusion with rounded, tinted, animated buttons and modern indicators.
// A button's colour comes from the "dubxTints" property (see DubxTheme::setSheet):
// keys "base", "checked" and "state:<wsjtxState>". A button with "dubxPulse" set
// breathes while it is active.
class DubxStyle final
  : public QProxyStyle
{
  Q_OBJECT

public:
  DubxStyle ();
  ~DubxStyle () override;

  void polish (QWidget *) override;
  void unpolish (QWidget *) override;
  using QProxyStyle::polish;
  using QProxyStyle::unpolish;

  void drawControl (ControlElement, QStyleOption const *, QPainter *, QWidget const *) const override;
  void drawPrimitive (PrimitiveElement, QStyleOption const *, QPainter *, QWidget const *) const override;
  QSize sizeFromContents (ContentsType, QStyleOption const *, QSize const&, QWidget const *) const override;
  int pixelMetric (PixelMetric, QStyleOption const * = nullptr, QWidget const * = nullptr) const override;
  int styleHint (StyleHint, QStyleOption const * = nullptr, QWidget const * = nullptr,
                 QStyleHintReturn * = nullptr) const override;

  bool eventFilter (QObject *, QEvent *) override;

  // the active accent of a button, invalid when it has none
  static QColor tintOf (QWidget const *);

private:
  qreal hoverLevel (QWidget const *) const;
  qreal pressLevel (QWidget const *) const;
  void animate (QWidget *, char const * key, qreal to, int ms);
  bool pulsing (QWidget const *) const;
  void drawButton (QStyleOptionButton const *, QPainter *, QWidget const *) const;
  // the chevrons of a combo box or a spin box, painted over what the style sheet drew
  void paintArrows (QWidget *) const;

  QTimer * m_pulseTimer;
  QSet<QWidget *> m_pulsers;
  qint64 m_epoch;
  bool m_overlaying;
};

#endif
