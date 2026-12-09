#ifndef WIDEBAND_PANEL_HPP
#define WIDEBAND_PANEL_HPP

// DUB wide mode: its state and its settings as a strip for the main window, so that
// the mode needs no window of its own.
//
// Folded it is one line: a lamp (grey: off, amber: on but no I/Q, green: receiving), what
// the receiver is doing, the source in short ("TCI, 192 kHz") and the button "I/Q setup".
// What the receiver is doing is said at more or at less length, as the width allows, and
// goes on a second line before anything of it would be cut off; the tool tip has all of it.
// The button unfolds the settings below it; they wrap into as many lines as the width
// needs.  A change waits for Apply, because each one starts the receiver again.  The
// settings unfold by themselves once, when the mode is on and no I/Q arrives.
//
//   auto * panel = new WidebandPanel {m_wideband, parent};   // objectName widebandPanel
//
// It reads and changes the settings of the WidebandMode it is given, and saves them
// through WidebandMode::saveSettings () (WidebandMode::setStore).

#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QToolButton;
class WidebandMode;

class WidebandPanel : public QWidget
{
  Q_OBJECT

public:
  explicit WidebandPanel (WidebandMode * mode, QWidget * parent = nullptr);

  // The settings below the state line
  bool setupShown () const;
  void setSetupShown (bool on);

signals:
  void applied ();

protected:
  void resizeEvent (QResizeEvent *) override;

private:
  void load ();                  // the mode's settings into the fields
  void apply ();
  void showSource (int source);
  void setDirty (bool dirty);
  void fillDevices ();
  void refreshState ();
  void fitSummary ();

  WidebandMode * mode_;
  QWidget * lamp_;
  QLabel * state_;
  QComboBox * source_;
  QComboBox * rate_;
  QWidget * tciBox_;
  QLineEdit * server_;
  QSpinBox * receiver_;
  QWidget * soundBox_;
  QComboBox * device_;
  QDoubleSpinBox * centre_;
  QWidget * linradBox_;
  QSpinBox * port_;
  QPushButton * apply_;
  QToolButton * more_;
  QWidget * setup_;
  QLabel * summary_;
  QCheckBox * swap_;
  QDoubleSpinBox * fadd_;
  QSpinBox * latency_;
  QDoubleSpinBox * from_;
  QDoubleSpinBox * to_;
  QSpinBox * workers_;
  bool loading_ = false;
  bool devicesFilled_ = false;
  bool unfoldedOnce_ = false;    // the settings were shown because nothing arrived
  // the search of the last period, for the state line (searched_ < 0: none yet)
  int searched_ = -1;
  int slices_ = 0;
  int decodes_ = 0;
  qint64 searchMs_ = 0;
};

#endif
