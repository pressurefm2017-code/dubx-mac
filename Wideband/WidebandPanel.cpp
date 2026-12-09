#include "WidebandPanel.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSpinBox>
#include <QStringList>
#include <QToolButton>
#include <QVBoxLayout>

#include "WidebandMode.hpp"

namespace
{
  constexpr int LineSpacing = 6;        // between the items of the state line

  // The state at a glance: grey (off), amber (on, no I/Q), green (receiving)
  class Lamp final : public QWidget
  {
  public:
    explicit Lamp (QWidget * parent = nullptr) : QWidget {parent} { setFixedSize (14, 14); }
    void setState (int state)
    {
      if (state == state_) return;
      state_ = state;
      update ();
    }

  protected:
    void paintEvent (QPaintEvent *) override
    {
      static QColor const colours[] = {QColor {0x8a, 0x8f, 0x98}, QColor {0xf0, 0xa0, 0x20}, QColor {0x2e, 0xc2, 0x6e}};
      QPainter p {this};
      p.setRenderHint (QPainter::Antialiasing);
      auto const c = colours[qBound (0, state_, 2)];
      p.setPen (QPen {c.darker (140), 1.0});
      p.setBrush (c);
      p.drawEllipse (QRectF {2.5, 2.5, 9.0, 9.0});
    }

  private:
    int state_ = 0;
  };

  // The state line.  It is given the state said at more and at less length, the longest
  // first, and shows the longest of these forms that fits its width in one line; if none
  // does, the shortest one on as many lines as it needs.  So nothing is ever cut off, and the
  // tool tip has the longest form whatever is shown.
  class StateLabel final : public QLabel
  {
  public:
    explicit StateLabel (QWidget * parent = nullptr)
      : QLabel {parent}
    {
      setTextFormat (Qt::PlainText);
      setWordWrap (true);
      setMinimumWidth (120);
      // the strip is never widened by a long text; it grows a line instead
      QSizePolicy policy {QSizePolicy::Ignored, QSizePolicy::Preferred};
      policy.setHeightForWidth (true);
      setSizePolicy (policy);
    }

    void setForms (QStringList const& forms)
    {
      if (forms == forms_) return;
      forms_ = forms;
      setToolTip (forms_.value (0));
      fit ();
    }

    // The width a form needs to stay in one line (the last form, if there are fewer)
    int widthOf (int form) const
    {
      return fontMetrics ().horizontalAdvance (forms_.value (qMin (form, forms_.size () - 1))) + 2 * margin () + 2;
    }

  protected:
    void resizeEvent (QResizeEvent * e) override
    {
      QLabel::resizeEvent (e);
      fit ();
    }

    void changeEvent (QEvent * e) override
    {
      QLabel::changeEvent (e);
      if (QEvent::FontChange == e->type () || QEvent::StyleChange == e->type ()) fit ();
    }

  private:
    void fit ()
    {
      int const room = contentsRect ().width () - 2 * margin () - 2;
      auto const metrics = fontMetrics ();
      for (auto const& form : forms_)
        if (metrics.horizontalAdvance (form) <= room)
          {
            put (form);
            return;
          }
      // None fits in one line: the shortest, on as many lines as it needs.  A word too long
      // even for a line of its own (an address, a path) may be broken after its punctuation.
      static QRegularExpression const stops {R"(([\\/:;,._)\]-])(?=\S))"};
      auto words = forms_.value (forms_.size () - 1).split (' ');
      for (auto& word : words)
        if (metrics.horizontalAdvance (word) > room) word.replace (stops, QStringLiteral ("\\1") + QChar {0x200b});
      put (words.join (' '));
    }

    void put (QString const& shown)
    {
      if (shown != text ()) setText (shown);
    }

    QStringList forms_;
  };

  // Items side by side, on as many lines as the width needs (after Qt's flow layout example)
  class FlowLayout final : public QLayout
  {
  public:
    explicit FlowLayout (QWidget * parent, int hSpacing = 12, int vSpacing = 4)
      : QLayout {parent}, h_ {hSpacing}, v_ {vSpacing}
    {
      setContentsMargins (0, 0, 0, 0);
    }
    ~FlowLayout () override { while (auto * item = takeAt (0)) delete item; }

    void addItem (QLayoutItem * item) override { items_.append (item); }
    int count () const override { return items_.size (); }
    QLayoutItem * itemAt (int i) const override { return items_.value (i); }
    QLayoutItem * takeAt (int i) override { return i >= 0 && i < items_.size () ? items_.takeAt (i) : nullptr; }
    Qt::Orientations expandingDirections () const override { return {}; }
    bool hasHeightForWidth () const override { return true; }
    int heightForWidth (int width) const override { return place (QRect {0, 0, width, 0}, false); }
    QSize sizeHint () const override { return minimumSize (); }
    QSize minimumSize () const override
    {
      QSize size;
      for (auto * item : items_) if (!item->isEmpty ()) size = size.expandedTo (item->minimumSize ());
      auto const m = contentsMargins ();
      return size + QSize {m.left () + m.right (), m.top () + m.bottom ()};
    }
    void setGeometry (QRect const& rect) override
    {
      QLayout::setGeometry (rect);
      place (rect, true);
    }

  private:
    int place (QRect const& rect, bool move) const
    {
      auto const m = contentsMargins ();
      auto const area = rect.adjusted (m.left (), m.top (), -m.right (), -m.bottom ());
      int x = area.x (), y = area.y (), lineHeight = 0;
      for (auto * item : items_)
        {
          if (item->isEmpty ()) continue;       // a hidden widget
          auto const size = item->sizeHint ();
          if (x > area.x () && x + size.width () > area.right () + 1)
            {
              x = area.x ();
              y += lineHeight + v_;
              lineHeight = 0;
            }
          if (move) item->setGeometry (QRect {QPoint {x, y}, size});
          x += size.width () + h_;
          lineHeight = qMax (lineHeight, size.height ());
        }
      return y + lineHeight - rect.y () + m.bottom ();
    }

    QList<QLayoutItem *> items_;
    int h_, v_;
  };

  // A caption and its field, kept together when the settings wrap
  QWidget * group (QString const& text, QWidget * field, QWidget * second = nullptr, QString const& between = {})
  {
    auto * w = new QWidget;
    auto * l = new QHBoxLayout {w};
    l->setContentsMargins (0, 0, 0, 0);
    l->setSpacing (5);
    if (!text.isEmpty ())
      {
        auto * c = new QLabel {text};
        c->setBuddy (field);
        l->addWidget (c);
      }
    l->addWidget (field);
    if (second)
      {
        if (!between.isEmpty ()) l->addWidget (new QLabel {between});
        l->addWidget (second);
      }
    return w;
  }

}

WidebandPanel::WidebandPanel (WidebandMode * mode, QWidget * parent)
  : QWidget {parent}
  , mode_ {mode}
{
  setObjectName ("widebandPanel");
  setAccessibleName (tr ("DUB wideband: I/Q input"));

  lamp_ = new Lamp {this};
  state_ = new StateLabel;
  state_->setObjectName ("widebandState");
  summary_ = new QLabel;
  summary_->setObjectName ("widebandSummary");
  summary_->setTextFormat (Qt::PlainText);
  summary_->setEnabled (false);          // the quiet colour of the theme
  more_ = new QToolButton;
  more_->setObjectName ("widebandPanelSetup");
  more_->setText (tr ("I/Q setup"));
  more_->setCheckable (true);
  more_->setArrowType (Qt::DownArrow);
  more_->setToolButtonStyle (Qt::ToolButtonTextBesideIcon);
  more_->setToolTip (tr ("Show or hide the settings of the wide mode: I/Q source, sample rate, centre frequency, decoders"));

  auto * line = new QHBoxLayout;
  line->setContentsMargins (0, 0, 0, 0);
  line->setSpacing (LineSpacing);
  line->addWidget (lamp_);
  line->addWidget (state_, 1);
  line->addWidget (summary_);
  line->addWidget (more_);

  // the settings
  source_ = new QComboBox;
  source_->setObjectName ("widebandPanelSource");
  source_->addItems ({tr ("TCI"), tr ("Sound card / VAC"), tr ("Linrad")});
  source_->setToolTip (tr ("Where the I/Q stream comes from: a TCI server (ExpertSDR, Thetis...),"
                           " a sound card or Virtual Audio Cable (I left, Q right), or Linrad's timf2 over the network"));
  rate_ = new QComboBox;
  rate_->setObjectName ("widebandPanelRate");
  for (int r : {48000, 96000, 128000, 192000, 256000}) rate_->addItem (tr ("%1 kHz").arg (r / 1000), r);
  rate_->setToolTip (tr ("I/Q sample rate = width of the band received. It must be the rate the source delivers."));
  server_ = new QLineEdit;
  server_->setObjectName ("widebandPanelTciServer");
  server_->setPlaceholderText ("127.0.0.1:50001");
  server_->setMinimumWidth (140);
  server_->setToolTip (tr ("TCI server of the SDR program, host:port"));
  receiver_ = new QSpinBox;
  receiver_->setObjectName ("widebandPanelTciReceiver");
  receiver_->setRange (0, 7);
  receiver_->setToolTip (tr ("Receiver of the SDR program whose I/Q is taken (0 = the first)"));
  device_ = new QComboBox;
  device_->setObjectName ("widebandPanelSoundDevice");
  device_->setSizeAdjustPolicy (QComboBox::AdjustToMinimumContentsLengthWithIcon);
  device_->setMinimumContentsLength (24);
  device_->setToolTip (tr ("Stereo input carrying I (left) and Q (right). For VAC set the same sample rate in its control panel."));
  centre_ = new QDoubleSpinBox;
  centre_->setObjectName ("widebandPanelSoundCentre");
  centre_->setDecimals (6);
  centre_->setRange (0.0, 100000.0);
  centre_->setSuffix (tr (" MHz"));
  centre_->setToolTip (tr ("RF frequency in the middle of the I/Q band: a sound card does not tell it"));
  port_ = new QSpinBox;
  port_->setObjectName ("widebandPanelUdpPort");
  port_->setRange (1024, 65535);
  port_->setToolTip (tr ("UDP port Linrad sends timf2 to (one RF channel, 16-bit or float)"));
  swap_ = new QCheckBox {tr ("Swap I and Q")};
  swap_->setObjectName ("widebandPanelSwapIQ");
  swap_->setToolTip (tr ("Tick it if the band is mirrored (stations appear on the wrong side of the centre)"));
  fadd_ = new QDoubleSpinBox;
  fadd_->setObjectName ("widebandPanelFAdd");
  fadd_->setRange (-100000.0, 100000.0);
  fadd_->setDecimals (6);
  fadd_->setSuffix (tr (" MHz"));
  fadd_->setToolTip (tr ("Added to the centre frequency: the offset of a transverter"));
  latency_ = new QSpinBox;
  latency_->setObjectName ("widebandPanelLatency");
  latency_->setRange (0, 2000);
  latency_->setSuffix (tr (" ms"));
  latency_->setToolTip (tr ("How late the I/Q arrives (SDR program, VAC buffers): the decodes' DT is corrected by it"));
  from_ = new QDoubleSpinBox;
  from_->setObjectName ("widebandPanelFrom");
  to_ = new QDoubleSpinBox;
  to_->setObjectName ("widebandPanelTo");
  for (auto * b : {from_, to_})
    {
      b->setRange (-128.0, 128.0);
      b->setDecimals (1);
      b->setSuffix (tr (" kHz"));
      b->setToolTip (tr ("Part of the band searched for stations, in kHz below (-) and above (+) the centre."
                         " Leave both at 0 to search the whole band."));
    }
  workers_ = new QSpinBox;
  workers_->setObjectName ("widebandPanelWorkers");
  workers_->setRange (0, 64);
  workers_->setSpecialValueText (tr ("automatic (%1)").arg (WidebandDecoder::defaultWorkers ()));
  workers_->setToolTip (tr ("Decoder programs running side by side. Automatic: half of the processor's cores, eight at most."));
  apply_ = new QPushButton {tr ("Apply")};
  apply_->setObjectName ("widebandPanelApply");
  apply_->setToolTip (tr ("Use the changed settings: the I/Q receiver starts again"));

  setup_ = new QWidget;
  setup_->setObjectName ("widebandSetup");
  auto * flow = new FlowLayout {setup_};
  flow->addWidget (group (tr ("Source:"), source_));
  flow->addWidget (tciBox_ = group (tr ("Server:"), server_, receiver_, tr ("receiver")));
  flow->addWidget (soundBox_ = group (tr ("Input:"), device_, centre_, tr ("centre")));
  flow->addWidget (linradBox_ = group (tr ("UDP port:"), port_));
  flow->addWidget (group (tr ("I/Q rate:"), rate_));
  flow->addWidget (swap_);
  flow->addWidget (group (tr ("Transverter:"), fadd_));
  flow->addWidget (group (tr ("Delay:"), latency_));
  flow->addWidget (group (tr ("Search from"), from_, to_, tr ("to")));
  flow->addWidget (group (tr ("Decoders:"), workers_));
  flow->addWidget (apply_);
  setup_->setVisible (false);

  auto * top = new QVBoxLayout {this};
  top->setContentsMargins (6, 3, 6, 3);
  top->setSpacing (4);
  top->addLayout (line);
  top->addWidget (setup_);

  // a change waits for Apply (every one of them would start the receiver again)
  auto const changed = [this] { if (!loading_) setDirty (true); };
  connect (source_, QOverload<int>::of (&QComboBox::currentIndexChanged), this, [this, changed] (int i) {
    showSource (i);
    changed ();
  });
  connect (rate_, QOverload<int>::of (&QComboBox::currentIndexChanged), this, changed);
  connect (device_, &QComboBox::currentTextChanged, this, changed);
  connect (server_, &QLineEdit::textEdited, this, changed);
  connect (server_, &QLineEdit::returnPressed, this, [this] { apply (); });
  for (auto * b : {receiver_, port_, latency_, workers_})
    connect (b, QOverload<int>::of (&QSpinBox::valueChanged), this, changed);
  for (auto * b : {centre_, fadd_, from_, to_})
    connect (b, QOverload<double>::of (&QDoubleSpinBox::valueChanged), this, changed);
  connect (swap_, &QCheckBox::toggled, this, changed);
  connect (apply_, &QPushButton::clicked, this, [this] { apply (); });
  connect (more_, &QToolButton::toggled, this, [this] (bool on) { setSetupShown (on); });

  connect (mode_, &WidebandMode::settingsChanged, this, [this] { load (); });
  connect (mode_, &WidebandMode::activeChanged, this, [this] (bool) {
    searched_ = -1;
    refreshState ();
  });
  connect (mode_, &WidebandMode::hintChanged, this, [this] { refreshState (); });
  connect (mode_, &WidebandMode::receivingChanged, this, [this] { refreshState (); });
  connect (mode_, &WidebandMode::status, this, [this] { refreshState (); });
  connect (mode_, &WidebandMode::centreChanged, this, [this] { refreshState (); });
  connect (mode_, &WidebandMode::periodDone, this,
           [this] (qint64, int searched, int total, int decodes, qint64 ms) {
             searched_ = searched;
             slices_ = total;
             decodes_ = decodes;
             searchMs_ = ms;
             refreshState ();
           });
  load ();
  refreshState ();
}

bool WidebandPanel::setupShown () const
{
  return more_->isChecked ();
}

void WidebandPanel::setSetupShown (bool on)
{
  if (more_->isChecked () != on) more_->setChecked (on);
  more_->setArrowType (on ? Qt::UpArrow : Qt::DownArrow);
  setup_->setVisible (on);
  fitSummary ();
}

void WidebandPanel::showSource (int source)
{
  tciBox_->setVisible (0 == source);
  soundBox_->setVisible (1 == source);
  linradBox_->setVisible (2 == source);
  if (1 == source) fillDevices ();
  if (setup_->layout ()) setup_->layout ()->invalidate ();
}

// The list of sound inputs asks the sound system: only when the sound card is chosen
void WidebandPanel::fillDevices ()
{
  if (devicesFilled_) return;
  devicesFilled_ = true;
  bool const was = loading_;
  loading_ = true;
  auto const wanted = mode_->settings ().iq.soundDevice;
  device_->clear ();
  device_->addItems (WidebandIqSource::inputDevices ());
  if (!wanted.isEmpty () && device_->findText (wanted) < 0) device_->addItem (wanted);
  device_->setCurrentText (wanted);
  loading_ = was;
}

void WidebandPanel::load ()
{
  loading_ = true;
  auto const s = mode_->settings ();
  source_->setCurrentIndex (int (s.iq.source));
  rate_->setCurrentIndex (qMax (0, rate_->findData (s.iq.rateHz)));
  server_->setText (s.iq.tciServer);
  receiver_->setValue (s.iq.tciReceiver);
  if (devicesFilled_)
    {
      if (!s.iq.soundDevice.isEmpty () && device_->findText (s.iq.soundDevice) < 0) device_->addItem (s.iq.soundDevice);
      device_->setCurrentText (s.iq.soundDevice);
    }
  centre_->setValue (s.iq.soundCentreHz / 1e6);
  port_->setValue (s.iq.udpPort);
  swap_->setChecked (s.iq.swapIQ);
  fadd_->setValue (s.iq.fAddHz / 1e6);
  latency_->setValue (int (s.iq.latencyMs));
  from_->setValue (s.fromHz / 1000.0);
  to_->setValue (s.toHz / 1000.0);
  workers_->setValue (s.workers);
  showSource (source_->currentIndex ());
  loading_ = false;
  setDirty (false);
}

void WidebandPanel::apply ()
{
  auto s = mode_->settings ();
  s.iq.source = WidebandIqConfig::Source (source_->currentIndex ());
  s.iq.rateHz = rate_->currentData ().toInt ();
  s.iq.tciServer = server_->text ().trimmed ();
  s.iq.tciReceiver = receiver_->value ();
  if (devicesFilled_) s.iq.soundDevice = device_->currentText ();
  s.iq.soundCentreHz = centre_->value () * 1e6;
  s.iq.udpPort = port_->value ();
  s.iq.swapIQ = swap_->isChecked ();
  s.iq.fAddHz = fadd_->value () * 1e6;
  s.iq.latencyMs = latency_->value ();
  s.fromHz = from_->value () * 1000.0;
  s.toHz = to_->value () * 1000.0;
  s.workers = workers_->value ();
  searched_ = -1;
  mode_->setSettings (s);          // -> settingsChanged -> load ()
  mode_->saveSettings ();
  Q_EMIT applied ();
}

void WidebandPanel::setDirty (bool dirty)
{
  apply_->setEnabled (dirty);
  apply_->setDefault (dirty);
}

void WidebandPanel::refreshState ()
{
  int lamp = 0;
  QStringList forms;        // the state, said at more and at less length (see StateLabel)
  if (!mode_->active ()) forms << tr ("Wideband is off");
  else if (!mode_->hint ().isEmpty ())
    {
      lamp = 1;
      // the first lines of the hint: "No I/Q stream" and why; the third says where the settings are (here).
      // What is wrong is never said shorter: it takes a second line if it must.
      auto const lines = mode_->hint ().split ('\n');
      auto text = lines.value (0);
      if (lines.size () > 2) text += QStringLiteral (": ") + lines.value (1);
      forms << text;
    }
  else if (!mode_->receiving ())
    {
      lamp = 1;
      forms << tr ("Starting the I/Q receiver...");
    }
  else
    {
      lamp = 2;
      auto const dot = QStringLiteral (" · ");
      int const rate = mode_->settings ().iq.rateHz / 1000;
      auto const centre = mode_->centreHz ();
      auto const where = centre > 0.0
        ? tr ("Receiving %1 kHz around %2 MHz").arg (rate).arg (centre / 1e6, 0, 'f', 6)
        : tr ("Receiving %1 kHz, centre frequency not known").arg (rate);
      auto const whereShort = centre > 0.0 ? tr ("%1 MHz").arg (centre / 1e6, 0, 'f', 3) : tr ("%1 kHz").arg (rate);
      // samples lost on the way (a busy computer, a poor network link to the SDR program)
      QString breaks, breaksShort;
      if (mode_->lostCount () > 0)
        {
          breaks = dot + tr ("stream breaks: %1").arg (mode_->lostCount ());
          breaksShort = dot + tr ("breaks: %1").arg (mode_->lostCount ());
        }
      auto const trouble = mode_->statusText ();
      if (!trouble.isEmpty ())
        {
          forms << where + dot + trouble + breaks
                << whereShort + dot + trouble + breaksShort
                << trouble;
        }
      else if (searched_ >= 0)
        {
          auto const seconds = searchMs_ / 1000.0;
          auto const search = tr ("slices %1/%2 in %3 s").arg (searched_).arg (slices_).arg (seconds, 0, 'f', 1);
          auto const found = tr ("decodes: %1").arg (decodes_);
          forms << where + dot + tr ("last period: %1 of %2 slices searched in %3 s, decodes: %4")
                     .arg (searched_).arg (slices_).arg (seconds, 0, 'f', 1).arg (decodes_) + breaks
                << where + dot + search + dot + found + breaksShort
                << whereShort + dot + search + dot + found + breaksShort
                << whereShort + dot + found + breaksShort
                << found + breaksShort;
        }
      else
        {
          forms << where + breaks << whereShort + breaksShort;
        }
    }
  static_cast<Lamp *> (lamp_)->setState (lamp);
  static_cast<StateLabel *> (state_)->setForms (forms);
  auto const s = mode_->settings ();
  summary_->setText (QStringLiteral ("%1, %2").arg (source_->itemText (int (s.iq.source)))
                     .arg (tr ("%1 kHz").arg (s.iq.rateHz / 1000)));
  fitSummary ();
  // Nothing arrives: most likely the source is not set up yet.  Show where it is set, once.
  if (!mode_->hint ().isEmpty () && !unfoldedOnce_)
    {
      unfoldedOnce_ = true;
      setSetupShown (true);
    }
}

// The source in short ("TCI, 192 kHz") is in the settings too.  It gives way when the state,
// said in its second form (the first is only wordier), would not fit beside it in one line.
// (Decided from the width of the strip, not from what is shown at the moment, so it cannot
// flip back and forth.)
void WidebandPanel::fitSummary ()
{
  bool show = !more_->isChecked ();
  if (show)
    {
      auto const m = layout ()->contentsMargins ();
      int const room = width () - m.left () - m.right () - lamp_->width () - more_->sizeHint ().width ()
        - summary_->sizeHint ().width () - 3 * LineSpacing;
      show = room >= static_cast<StateLabel *> (state_)->widthOf (1);
    }
  if (show == summary_->isHidden ()) summary_->setVisible (show);
}

void WidebandPanel::resizeEvent (QResizeEvent * e)
{
  QWidget::resizeEvent (e);
  fitSummary ();
}
