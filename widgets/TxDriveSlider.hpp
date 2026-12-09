// -*- Mode: C++ -*-
#ifndef TXDRIVESLIDER_HPP
#define TXDRIVESLIDER_HPP

#include <QColor>
#include <QPalette>
#include <QSlider>

class QVariantAnimation;

class TxDriveSlider final
  : public QSlider
{
  Q_OBJECT

public:
  explicit TxDriveSlider (QWidget * parent = nullptr);
  QSize sizeHint () const override;
  QSize minimumSizeHint () const override;

  // Hue-free colour for the attenuation scale: the palette's Mid lightness,
  // or WindowText when Mid is too close to the Window background to be seen.
  static QColor scaleColor (QPalette const&);

protected:
  void paintEvent (QPaintEvent * event) override;
  void sliderChange (SliderChange) override;

private:
  // dB labels for the major ticks: "-10" when they fit beside the handle, "10" when only
  // that fits, none otherwise
  QString majorLabel (int value, bool signedLabels) const;
  int labelWidth (bool signedLabels) const;
  // the slider of the modern looks: groove, the part in use, thumb, ticks and dB numbers
  void paintModern ();

  // The handle glides to a value set by the program (a band's remembered drive) instead of
  // jumping; a drag, a click or a key still moves it at once.
  QVariantAnimation * m_glide;
  int m_shown;
};

#endif // TXDRIVESLIDER_HPP
