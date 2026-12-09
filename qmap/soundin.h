#ifndef SOUNDIN_H
#define SOUNDIN_H

#include <QtCore>
#include <QtNetwork/QUdpSocket>
#include <QDebug>
#include <valarray>
#include <atomic>

// Thread gets audio data from soundcard and signals when a buffer of
// specified size is available.
class SoundInThread : public QThread
{
  Q_OBJECT
  bool quitExecution;           // if true, thread exits gracefully
  double m_rate;                // sample rate
  unsigned bufSize;             // user's buffer size

protected:
  virtual void run();

public:
  bool m_dataSinkBusy;

  SoundInThread():
    quitExecution(false),
    m_rate(0),
    bufSize(0),
    m_dataSinkBusy(false)
  {
  }

  void setScale(qint32 n);
  void setPort(qint32 n);
  void setRate(double rate);
  void setBufSize(unsigned bufSize);
  void setNetwork(bool b);
  void setMonitoring(bool b);
  void setFadd(double x);
  void setNrx(int n);
  void setPeriod(int n);
  void setTci(bool on, const QString& server, int receiver);  //I/Q from a TCI server instead of UDP
  void setSwapIQ(bool b);
  void setSoundCard(bool on, const QString& device, double centreMHz);   //I/Q from a sound card
  static QStringList inputDevices();  //"host API: name" of every stereo input PortAudio offers
  bool tci() const {return m_tci;}
  // VFO A of the TCI receiver (MHz, plus Fadd) as DUBX shows it, 0 when unknown.  The I/Q
  // centre (dds) the samples are relative to may differ from it and stays in datcom_.fcenter.
  double vfoMHz() const {double const f = m_vfoMHz; return f > 0.0 ? f + m_fAdd : 0.0;}
  QString statusText();         //Why no usable samples are arriving; empty when all is well
  int  nrx();
  int  mhsym();

signals:
  void bufferAvailable(std::valarray<qint16> samples, double rate);
  void readyForFFT(int k);
  void error(const QString& message);
  void status(const QString& message);

public slots:
  void quit();

private:
  void inputUDP();
  void inputTCI();
  void inputSoundCard();
  void setStatus(const QString& text);
  void checkRate(int npairs, const char* source);
  void swapIQ(int k0, int k1);

  bool    m_tci {false};
  QString m_tciServer {"localhost:40001"};   //host:port
  int     m_tciReceiver {0};
  std::atomic<double> m_vfoMHz {0.0};      //Written by inputTCI(), read by the GUI
  bool    m_swapIQ {false};
  bool    m_snd {false};
  QString m_sndDevice;
  double  m_sndCentre {0.0};
  QMutex  m_statusMutex;
  QString m_status;
  bool    m_rateWrong {false};  //Samples are arriving at another rate than QMAP is set to
  QElapsedTimer m_rateClock;
  qint64  m_rateStart {0};
  qint64  m_rateLast {0};
  qint64  m_rateCount {0};

  double m_fAdd;
  bool   m_net;
  bool   m_monitoring;
  qint32 m_nrx;
  qint32 m_hsym;
  qint32 m_udpPort;
  qint32 m_TRperiod;
  qint32 m_TRperiod0;
  qint32 m_dB;

  QUdpSocket *udpSocket;
};

extern "C" {
  void recvpkt_(int* nsam, quint16* iblk, qint8* nrx, int* k,
                double s1[], double s2[], int* ndb);
}

#endif // SOUNDIN_H
