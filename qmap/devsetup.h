#ifndef DEVSETUP_H
#define DEVSETUP_H

#include <QDialog>
#include "ui_devsetup.h"

class DevSetup : public QDialog
{
  Q_OBJECT
public:
  DevSetup(QWidget *parent=0);
  ~DevSetup();

  void initDlg();
  qint32  m_fCal;
  qint32  m_udpPort;
  qint32  m_iqRate;       //IQ sample rate (Hz) to use at the next start
  qint32  m_astroFont;
  qint32  m_dB;

  double  m_fAdd;
  double  m_TxOffset;

  bool    m_network;
  bool    m_tci;          //I/Q input from a TCI server instead of UDP (at the next start)
  QString m_tciServer;    //host:port
  qint32  m_tciReceiver;
  bool    m_swapIQ;
  bool    m_sndMenu;      //The sound card is offered as a source (File | Activate sound card input)
  bool    m_sndCard;      //I/Q input from a sound card (at the next start)
  QString m_sndDevice;    //"host API: device name"
  double  m_sndCentre;    //Centre frequency of its I/Q, MHz
  bool    m_restartSoundIn;

  int     m_myCallColor;

  QString m_myCall;
  QString m_myGrid;
  QString m_saveDir;
  QString m_azelDir;

  QString m_otherUrl;  //liveCQ
  bool m_w3szUrl;      //liveCQ

public slots:
  void accept();
  void onButtonClicked();

private:
  int r,g,b,r0,g0,b0,r1,g1,b1,r2,g2,b2,r3,g3,b3;
  Ui::DialogSndCard ui;
  class QComboBox * m_cbSndIn {nullptr};
  class QLineEdit * m_sndCentreEntry {nullptr};
};

#endif // DEVSETUP_H
