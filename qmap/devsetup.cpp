#include "devsetup.h"
#include "mainwindow.h"
#include <QTextStream>
#include <QGroupBox>
#include <QFormLayout>
#include "soundin.h"
#include <QDebug>
#include <cstdio>

//----------------------------------------------------------- DevSetup()
DevSetup::DevSetup(QWidget *parent) :	QDialog(parent)
{
  ui.setupUi(this);	//setup the dialog form
  m_restartSoundIn=false;

  QButtonGroup *buttonGroup = new QButtonGroup(this);
  buttonGroup->addButton(ui.w3szBut);
  buttonGroup->addButton(ui.otherBut);

  connect(buttonGroup, SIGNAL(buttonClicked(int)), this, SLOT(onButtonClicked(int)));
}

DevSetup::~DevSetup()
{
}

void DevSetup::initDlg()
{
  ui.myCallEntry->setText(m_myCall);
  ui.myGridEntry->setText(m_myGrid);
  ui.astroFont->setValue(m_astroFont);
  ui.myCallColor->addItems({"","red","green","cyan"});
  ui.myCallColor->setCurrentIndex(m_myCallColor);
  ui.saveDirEntry->setText(m_saveDir);
  ui.azelDirEntry->setText(m_azelDir);
  ui.fCalSpinBox->setValue(m_fCal);
  ui.faddEntry->setText(QString::number(m_fAdd,'f',3));
  ui.sbPort->setValue(m_udpPort);
  ui.cbIqRate->clear();
  for (int rate : {96000, 128000, 192000, 256000})
    ui.cbIqRate->addItem(QString::number(rate/1000) + " kHz", rate);
  int const iRate = ui.cbIqRate->findData(m_iqRate);
  ui.cbIqRate->setCurrentIndex(iRate >= 0 ? iRate : 0);
  ui.sb_dB->setValue(m_dB);
// The sound card as a third source, with its device list, once it has been activated in the
// File menu.  Every host API PortAudio was built with is listed (MME, DirectSound, WASAPI,
// WDM-KS; ASIO where the library has it), stereo inputs only: left is I, right is Q.
  if (m_sndMenu) {
    ui.cbSource->addItem("Sound card");
    auto * box = new QGroupBox {tr("Sound card (I/Q on left/right)"), this};
    auto * form = new QFormLayout {box};
    m_cbSndIn = new QComboBox {box};
    m_cbSndIn->setToolTip(tr("Audio input device, by host API. WDM-KS and ASIO give the lowest latency; "
                             "WASAPI and MME work with every card. The device must offer the I/Q sample rate set here."));
    QStringList const devices = SoundInThread::inputDevices();
    m_cbSndIn->addItems(devices);
    if (devices.isEmpty()) m_cbSndIn->addItem(tr("(no stereo input device found)"));
    int const i = m_cbSndIn->findText(m_sndDevice);
    if (i >= 0) m_cbSndIn->setCurrentIndex(i);
    m_sndCentreEntry = new QLineEdit {QString::number(m_sndCentre,'f',6), box};
    m_sndCentreEntry->setToolTip(tr("Frequency at the centre of the sound card's I/Q spectrum, MHz (the receiver's LO)."));
    form->addRow(tr("Device:"), m_cbSndIn);
    form->addRow(tr("Centre frequency (MHz):"), m_sndCentreEntry);
    ui.verticalLayout_6->addWidget(box);
  }
  ui.cbSource->setCurrentIndex(m_sndMenu && m_sndCard ? 2 : m_tci ? 1 : 0);
  auto sourceChanged = [this] (int i) {       //Only the chosen source's fields can be edited
    ui.sbPort->setEnabled(i==0);
    ui.tciServerEntry->setEnabled(i==1);
    ui.sbTciRx->setEnabled(i==1);
    if (m_cbSndIn) m_cbSndIn->setEnabled(i==2);
    if (m_sndCentreEntry) m_sndCentreEntry->setEnabled(i==2);
  };
  connect(ui.cbSource, QOverload<int>::of(&QComboBox::currentIndexChanged), this, sourceChanged);
  sourceChanged(ui.cbSource->currentIndex());
  ui.tciServerEntry->setText(m_tciServer);
  ui.sbTciRx->setValue(m_tciReceiver);
  ui.cbSwapIQ->setChecked(m_swapIQ);
  ui.otherUrlBox->setText(m_otherUrl);
  if(m_w3szUrl) ui.w3szBut->setChecked(true);
  else ui.otherBut->setChecked(true);
}

//------------------------------------------------------- accept()
void DevSetup::accept()
{
  // Called when OK button is clicked.
  // Check to see whether SoundInThread must be restarted,
  // and save user parameters.

  m_myCall=ui.myCallEntry->text();
  m_myGrid=ui.myGridEntry->text();
  m_astroFont=ui.astroFont->value();
  m_myCallColor=ui.myCallColor->currentIndex();
  m_saveDir=ui.saveDirEntry->text();
  m_azelDir=ui.azelDirEntry->text();
  m_fCal=ui.fCalSpinBox->value();
  m_fAdd=ui.faddEntry->text().toDouble();
  m_udpPort=ui.sbPort->value();
  m_iqRate=ui.cbIqRate->currentData().toInt();
  m_dB=ui.sb_dB->value();
  m_tci=ui.cbSource->currentIndex()==1;
  m_sndCard=m_cbSndIn && ui.cbSource->currentIndex()==2 && !SoundInThread::inputDevices().isEmpty();
  if (m_cbSndIn && m_sndCard) m_sndDevice=m_cbSndIn->currentText();
  if (m_sndCentreEntry) m_sndCentre=m_sndCentreEntry->text().toDouble();
  m_tciServer=ui.tciServerEntry->text().trimmed();
  m_tciReceiver=ui.sbTciRx->value();
  m_swapIQ=ui.cbSwapIQ->isChecked();
  m_otherUrl=ui.otherUrlBox->text();
  m_w3szUrl = ui.w3szBut->isChecked();
  QDialog::accept();
}

void DevSetup::onButtonClicked()
{
  if(ui.w3szBut->isChecked())
  {

  }
}
