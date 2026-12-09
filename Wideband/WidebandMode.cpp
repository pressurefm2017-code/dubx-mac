#include "WidebandMode.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QSettings>
#include <QSpinBox>
#include <QThread>
#include <QVBoxLayout>

//------------------------------------------------------------------------------ settings
void WidebandSettings::read (QSettings& s)
{
  s.beginGroup ("Wideband");
  iq.source = WidebandIqConfig::Source (qBound (0, s.value ("Source", int (WidebandIqConfig::Tci)).toInt (), 2));
  iq.tciServer = s.value ("TciServer", iq.tciServer).toString ();
  iq.tciReceiver = qBound (0, s.value ("TciReceiver", iq.tciReceiver).toInt (), 7);
  iq.soundDevice = s.value ("SoundDevice", iq.soundDevice).toString ();
  iq.soundCentreHz = s.value ("SoundCentreHz", iq.soundCentreHz).toDouble ();
  iq.udpPort = qBound (1024, s.value ("UdpPort", iq.udpPort).toInt (), 65535);
  iq.rateHz = s.value ("RateHz", iq.rateHz).toInt ();
  if (!WidebandIqSource::supportedRate (iq.rateHz)) iq.rateHz = 192000;
  iq.swapIQ = s.value ("SwapIQ", iq.swapIQ).toBool ();
  iq.gainDb = s.value ("GainDb", iq.gainDb).toDouble ();
  iq.latencyMs = s.value ("LatencyMs", iq.latencyMs).toDouble ();
  iq.fAddHz = s.value ("FAddHz", iq.fAddHz).toDouble ();
  workers = qBound (0, s.value ("Workers", workers).toInt (), 64);
  fromHz = s.value ("FromHz", fromHz).toDouble ();
  toHz = s.value ("ToHz", toHz).toDouble ();
  s.endGroup ();
}

void WidebandSettings::write (QSettings& s) const
{
  s.beginGroup ("Wideband");
  s.setValue ("Source", int (iq.source));
  s.setValue ("TciServer", iq.tciServer);
  s.setValue ("TciReceiver", iq.tciReceiver);
  s.setValue ("SoundDevice", iq.soundDevice);
  s.setValue ("SoundCentreHz", iq.soundCentreHz);
  s.setValue ("UdpPort", iq.udpPort);
  s.setValue ("RateHz", iq.rateHz);
  s.setValue ("SwapIQ", iq.swapIQ);
  s.setValue ("GainDb", iq.gainDb);
  s.setValue ("LatencyMs", iq.latencyMs);
  s.setValue ("FAddHz", iq.fAddHz);
  s.setValue ("Workers", workers);
  s.setValue ("FromHz", fromHz);
  s.setValue ("ToHz", toHz);
  s.endGroup ();
}

//------------------------------------------------------------------------------ the mode
WidebandMode::WidebandMode (QObject * parent)
  : QObject {parent}
  , source_ {&segments_}
  , decoder_ {&segments_}
{
  qRegisterMetaType<QVector<float>> ("QVector<float>");
  qRegisterMetaType<QVector<WidebandLabel>> ("QVector<WidebandLabel>");
  connect (&source_, &WidebandIqSource::periodReady, &decoder_, &WidebandDecoder::periodReady);
  connect (&source_, &WidebandIqSource::spectrumRow, this, &WidebandMode::spectrumRow);
  connect (&source_, &WidebandIqSource::spectrumRow, this, [this] {
    lastRow_.start ();
    if (!receiving_) updateHint ();
  });
  // No I/Q for three seconds: the wide waterfall says why instead of staying black
  watch_.setInterval (1000);
  connect (&watch_, &QTimer::timeout, this, &WidebandMode::updateHint);
  connect (&source_, &WidebandIqSource::centreChanged, this, &WidebandMode::centreChanged);
  connect (&source_, &WidebandIqSource::status, this, &WidebandMode::setStatus);
  connect (&decoder_, &WidebandDecoder::status, this, &WidebandMode::setStatus);
  connect (&decoder_, &WidebandDecoder::periodDone, this, &WidebandMode::periodDone);
  connect (&decoder_, &WidebandDecoder::decoded, this, [this] (WidebandDecode const& d) {
    // labels: the stations of this period and of the one before (the other T/R sequence)
    for (int i = labels_.size () - 1; i >= 0; --i)
      if (labelPeriods_[i] < d.periodIndex - 1)
        {
          labels_.remove (i);
          labelPeriods_.remove (i);
        }
    auto const call = senderCall (d.message);
    if (!call.isEmpty ())
      {
        int i = 0;
        while (i < labels_.size () && labels_[i].call != call) ++i;
        if (i == labels_.size ())
          {
            labels_.push_back ({});
            labelPeriods_.push_back (0);
          }
        // (with the DT of the frame decoded and the start of its period on the clock by which
        // the samples arrive, which is behind the period itself by the delay of the I/Q the
        // receiver runs with - not always that of the settings: the wide waterfall stamps its
        // rows by that clock and outlines the frames received)
        labels_[i] = {d.rfHz, call, d.snr,
                      d.periodIndex * qint64 (d.period) * 1000 + qRound64 (source_.config ().latencyMs), d.dt};
        labelPeriods_[i] = d.periodIndex;
        Q_EMIT labelsChanged (labels_);
      }
    Q_EMIT decoded (d);
  });
}

// The station that sent a message: "CQ K1ABC FN42", "CQ DX K1ABC FN42", "G4XYZ K1ABC R-15"
QString WidebandMode::senderCall (QString const& message)
{
  auto const w = message.split (' ', Qt::SkipEmptyParts);
  if (w.size () < 2) return {};
  if (w[0] == QLatin1String ("CQ") && w.size () >= 3)
    {
      // a CQ modifier: DX, a continent, a contest word or a frequency (letters or digits only, no
      // digit-and-letter mix as in a callsign)
      static QRegularExpression const modifier {"^([A-Z]{1,4}|[0-9]{3})$"};
      if (modifier.match (w[1]).hasMatch ()) return w[2];
    }
  return w[1];
}

WidebandMode::~WidebandMode ()
{
  blockSignals (true);   // its receivers (the main window's widgets) may be gone already
  stopAll ();
}

void WidebandMode::setStatus (QString const& s)
{
  status_ = s;
  Q_EMIT status (s);
  updateHint ();
}

void WidebandMode::updateHint ()
{
  bool const receiving = active_ && lastRow_.isValid () && lastRow_.elapsed () < 3000;
  if (receiving != receiving_)
    {
      receiving_ = receiving;
      Q_EMIT receivingChanged (receiving_);
    }
  QString text;
  // (not in the first seconds after a start: the source needs them to connect)
  if (active_ && sinceStart_.isValid () && sinceStart_.elapsed () >= 3000
      && !(lastRow_.isValid () && lastRow_.elapsed () < 3000))
    {
      auto const why = source_.statusText ().isEmpty () ? status_ : source_.statusText ();
      text = tr ("No I/Q stream");
      if (!why.isEmpty ()) text += '\n' + why;
      text += '\n' + tr ("Set the source: Decode > Wideband I/Q input...");
    }
  if (text == hint_) return;
  hint_ = text;
  Q_EMIT hintChanged (hint_);
}

void WidebandMode::readSettings (QSettings& s)
{
  settings_.read (s);
}

void WidebandMode::writeSettings (QSettings& s) const
{
  settings_.write (s);
}

void WidebandMode::saveSettings ()
{
  if (store_) settings_.write (*store_);
}

void WidebandMode::setSettings (WidebandSettings const& s)
{
  settings_ = s;
  if (active_) restart ();
  Q_EMIT settingsChanged ();
}

void WidebandMode::setActive (bool on)
{
  if (on == active_) return;
  active_ = on;
  lastRow_.invalidate ();
  if (on)
    {
      restart ();
      watch_.start ();
    }
  else
    {
      watch_.stop ();
      stopAll ();
    }
  updateHint ();
  Q_EMIT activeChanged (active_);
}

void WidebandMode::setDemo (bool on, double centreHz)
{
  if (on == demo_ && (!on || centreHz == demoCentre_)) return;
  demo_ = on;
  demoCentre_ = centreHz;
  if (active_) restart ();
}

void WidebandMode::setPeriod (int period, int submode)
{
  bool const newPeriod = period != params_.period;
  bool const newLetter = submode != params_.submode;
  params_.period = period;
  params_.submode = submode;
  if (!active_) return;
  // a new period is a new size of everything; a new letter only concerns the decoders,
  // which take it with the next period
  if (newPeriod) restart ();
  else if (newLetter) decoder_.setParams (params_);
}

void WidebandMode::setDecodeParams (WidebandDecodeParams const& p)
{
  int const period = params_.period, submode = params_.submode;
  params_ = p;
  params_.period = period;
  params_.submode = submode;
  params_.fromHz = settings_.fromHz;
  params_.toHz = settings_.toHz;
  decoder_.setParams (params_);
}

void WidebandMode::stopAll ()
{
  source_.stop ();
  decoder_.stop ();
  segments_.release ();
  labels_.clear ();
  labelPeriods_.clear ();
  Q_EMIT labelsChanged (labels_);
}

void WidebandMode::restart ()
{
  stopAll ();
  auto iq = settings_.iq;
  iq.period = params_.period;
  if (demo_)
    {
      // the demo's band, as it is made: no swap, gain, delay or transverter
      iq.source = WidebandIqConfig::Demo;
      iq.soundCentreHz = demoCentre_;
      iq.swapIQ = false;
      iq.gainDb = 0.0;
      iq.latencyMs = 0.0;
      iq.fAddHz = 0.0;
    }
  source_.setConfig (iq);
  params_.fromHz = settings_.fromHz;
  params_.toHz = settings_.toHz;
  decoder_.setParams (params_);
  lastRow_.invalidate ();
  sinceStart_.start ();
  if (!decoder_.start (settings_.workers)) return;
  source_.start ();
}

//------------------------------------------------------------------------------ dialog
bool WidebandMode::editSettings (QWidget * parent)
{
  QDialog dlg {parent};
  dlg.setObjectName ("widebandSettingsDialog");
  dlg.setWindowTitle (tr ("DUB wideband: I/Q input"));
  auto * form = new QFormLayout;
  auto s = settings_;

  auto * source = new QComboBox;
  source->setObjectName ("widebandSource");
  source->addItems ({tr ("TCI server (ExpertSDR, Thetis...)"), tr ("Sound card / VAC (I left, Q right)"),
                     tr ("Linrad timf2 (network)")});
  source->setCurrentIndex (int (s.iq.source));
  form->addRow (tr ("Source:"), source);

  auto * rate = new QComboBox;
  rate->setObjectName ("widebandRate");
  for (int r : {48000, 96000, 128000, 192000, 256000}) rate->addItem (tr ("%1 kHz").arg (r / 1000), r);
  rate->setCurrentIndex (qMax (0, rate->findData (s.iq.rateHz)));
  form->addRow (tr ("I/Q rate:"), rate);

  // The rows of the three sources are in the same form, so that all fields line up;
  // only those of the chosen source are shown
  QVector<QVector<QWidget *>> rows (3);
  auto const addRow = [&] (int src, QString const& label, QWidget * field) {
    form->addRow (label, field);
    rows[src] << field << form->labelForField (field);
  };
  auto const addNote = [&] (int src, QString const& text) {
    auto * note = new QLabel {text};
    note->setWordWrap (true);
    form->addRow (note);
    rows[src] << note;
  };
  // TCI
  auto * server = new QLineEdit {s.iq.tciServer};
  server->setObjectName ("widebandTciServer");
  auto * receiver = new QSpinBox;
  receiver->setObjectName ("widebandTciReceiver");
  receiver->setRange (0, 7);
  receiver->setValue (s.iq.tciReceiver);
  addRow (0, tr ("Server (host:port):"), server);
  addRow (0, tr ("Receiver:"), receiver);
  // sound card
  auto * device = new QComboBox;
  device->setObjectName ("widebandSoundDevice");
  device->addItems (WidebandIqSource::inputDevices ());
  if (device->findText (s.iq.soundDevice) < 0 && !s.iq.soundDevice.isEmpty ()) device->addItem (s.iq.soundDevice);
  device->setCurrentText (s.iq.soundDevice);
  auto * centre = new QDoubleSpinBox;
  centre->setObjectName ("widebandSoundCentre");
  centre->setDecimals (6);
  centre->setRange (0.0, 100000.0);
  centre->setSuffix (tr (" MHz"));
  centre->setValue (s.iq.soundCentreHz / 1e6);
  addRow (1, tr ("Input:"), device);
  addRow (1, tr ("Centre frequency:"), centre);
  addNote (1, tr ("For VAC set the same sample rate in its control panel."));
  // Linrad
  auto * port = new QSpinBox;
  port->setObjectName ("widebandUdpPort");
  port->setRange (1024, 65535);
  port->setValue (s.iq.udpPort);
  addRow (2, tr ("UDP port:"), port);
  addNote (2, tr ("Linrad: one RF channel, 16-bit or float timf2 output."));
  auto const showRows = [&dlg, rows] (int src) {
    for (int i = 0; i < rows.size (); ++i)
      for (auto * w : rows[i]) w->setVisible (i == src);
    dlg.adjustSize ();
  };
  connect (source, QOverload<int>::of (&QComboBox::currentIndexChanged), &dlg, showRows);

  auto * swap = new QCheckBox {tr ("Swap I and Q")};
  swap->setObjectName ("widebandSwapIQ");
  swap->setChecked (s.iq.swapIQ);
  form->addRow (swap);
  auto * fadd = new QDoubleSpinBox;
  fadd->setObjectName ("widebandFAdd");
  fadd->setRange (-100000.0, 100000.0);
  fadd->setDecimals (6);
  fadd->setSuffix (tr (" MHz"));
  fadd->setValue (s.iq.fAddHz / 1e6);
  form->addRow (tr ("Add to the frequency (transverter):"), fadd);
  auto * latency = new QSpinBox;
  latency->setObjectName ("widebandLatency");
  latency->setRange (0, 2000);
  latency->setSuffix (tr (" ms"));
  latency->setValue (int (s.iq.latencyMs));
  form->addRow (tr ("Delay of the I/Q:"), latency);
  auto * from = new QDoubleSpinBox;
  from->setObjectName ("widebandFrom");
  auto * to = new QDoubleSpinBox;
  to->setObjectName ("widebandTo");
  for (auto * b : {from, to})
    {
      b->setRange (-128.0, 128.0);
      b->setDecimals (1);
      b->setSuffix (tr (" kHz"));
    }
  from->setValue (s.fromHz / 1000.0);
  to->setValue (s.toHz / 1000.0);
  auto * range = new QWidget;
  auto * rl = new QHBoxLayout {range};
  rl->setContentsMargins (0, 0, 0, 0);
  rl->addWidget (from);
  rl->addWidget (new QLabel {tr ("to")});
  rl->addWidget (to);
  range->setToolTip (tr ("Part of the band searched for stations, in kHz below (-) and above (+) the centre."
                         " Leave both at 0 to search the whole band."));
  form->addRow (tr ("Search from the centre (0 to 0: whole band):"), range);
  auto * workers = new QSpinBox;
  workers->setObjectName ("widebandWorkers");
  workers->setRange (0, 64);
  workers->setSpecialValueText (tr ("automatic (%1)").arg (WidebandDecoder::defaultWorkers ()));
  workers->setToolTip (tr ("Decoder programs running side by side. Automatic: half of the processor's cores, eight at most."));
  workers->setValue (s.workers);
  form->addRow (tr ("Decoder processes:"), workers);

  auto * buttons = new QDialogButtonBox {QDialogButtonBox::Ok | QDialogButtonBox::Cancel};
  connect (buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect (buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  auto * top = new QVBoxLayout {&dlg};
  top->addLayout (form);
  top->addWidget (buttons);
  showRows (source->currentIndex ());
  if (dlg.exec () != QDialog::Accepted) return false;

  s.iq.source = WidebandIqConfig::Source (source->currentIndex ());
  s.iq.rateHz = rate->currentData ().toInt ();
  s.iq.tciServer = server->text ().trimmed ();
  s.iq.tciReceiver = receiver->value ();
  s.iq.soundDevice = device->currentText ();
  s.iq.soundCentreHz = centre->value () * 1e6;
  s.iq.udpPort = port->value ();
  s.iq.swapIQ = swap->isChecked ();
  s.iq.fAddHz = fadd->value () * 1e6;
  s.iq.latencyMs = latency->value ();
  s.fromHz = from->value () * 1000.0;
  s.toHz = to->value () * 1000.0;
  s.workers = workers->value ();
  setSettings (s);
  return true;
}
