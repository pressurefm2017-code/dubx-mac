#include "soundin.h"
#include "qmap_runtime_config.h"
#include "Transceiver/TCIStream.hpp"
#include <QtWebSockets/QWebSocket>
#include "Network/LinradPacket.hpp"
#include <math.h>
#include <portaudio.h>
#include <vector>
#include <QMutex>

#ifdef Q_OS_WIN32
#include <windows.h>
#else
#include <sys/socket.h>
#endif

#define FRAMES_PER_BUFFER 1024

extern "C"
{
  extern struct
  {
    double d8[qmap_runtime::MAX_NSMAX];   //This is "common/datcom/..." in fortran
    float ss[400*qmap_runtime::MAX_NFFT];
    float savg[qmap_runtime::MAX_NFFT];   //Avg spectra at 0,45,90,135 deg pol
    double fcenter;                   //Center freq from Linrad (MHz)
    int nutc;                         //UTC as integer, HHMM
    float fselected;                  //Selected frequency for nagain decodes
    int mousedf;                      //User-selected DF
    int mousefqso;                    //User-selected QSO freq (kHz)
    int nagain;                       //1 ==> decode only at fQSO +/- Tol
    int ndepth;                       //How much hinted decoding to do?
    int ndiskdat;                     //1 ==> data read from *.iq file
    int ntx60;                        //Number of seconds transmitted in Q65-60x
    int newdat;                       //1 ==> new data, must do long FFT
    int nfa;                          //Low decode limit (kHz)
    int nfb;                          //High decode limit (kHz)
    int nfcal;                        //Frequency correction, for calibration (Hz)
    int nfshift;                      //Shift of displayed center freq (kHz)
    int ntx30a;                       //Number of seconds transmitted in first half minute , Q65-30x
    int ntx30b;                       //Number of seconds transmitted in second half minute, Q65-30x
    int ntol;                         //+/- decoding range around fQSO (Hz)
    int junk5;                        //
    int junk4;                        //
    int nfsample;                     //Input sample rate
    int junk3;                        //
    int nBaseSubmode;                 //Base submode for Q65-60x (aka m_modeQ65)
    int ndop00;                       //EME Self Doppler
    int nsave;                        //Number of s3(64,63) spectra saved
    int max_drift;                    //Maximum Q65 drift: units symbol_rate/TxT
    int offset;                       //Offset in Hz
    int nhsym;                        //Number of available JT65 half-symbols
    char mycall[12];
    char mygrid[6];
    char hiscall[12];
    char hisgrid[6];
    char datetime[20];
    int junk1;                        //Used to test extent of copy to shared memory
    int junk2;
    bool bAlso30;                     //Process for 30-second submode as well as 60-second
  } datcom_;
}

namespace
{
  struct COMWrapper
  {
    explicit COMWrapper ()
    {
#ifdef Q_OS_WIN32
      // required because Qt only does this for GUI thread
      CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
#endif
    }
    ~COMWrapper ()
    {
#ifdef Q_OS_WIN32
      CoUninitialize ();
#endif
    }
  };
}

void SoundInThread::run()                           //SoundInThread::run()
{
  quitExecution = false;
  setStatus("");
  m_rateWrong = false;
  m_rateClock.start();
  m_rateLast = -100000;

  if (m_snd) {
    inputSoundCard();
    return;
  }
  if (m_tci) {
    inputTCI();
    return;
  }
  if (m_net) {
    inputUDP();
    return;
  }
}

void SoundInThread::setTci(bool on, const QString& server, int receiver)   //setTci()
{
  if (isRunning()) return;
  m_tci = on;
  m_tciServer = server;
  m_tciReceiver = receiver;
}

void SoundInThread::setSoundCard(bool on, const QString& device, double centreMHz)
{
  if (isRunning()) return;
  m_snd = on;
  m_sndDevice = device;
  m_sndCentre = centreMHz;
}

namespace
{
  // "MME: Line 1 (...)": the host API first, since the same card appears once under each
  QString sndLabel(int id)
  {
    PaDeviceInfo const * d = Pa_GetDeviceInfo(id);
    if (!d || d->maxInputChannels < 2) return {};
    PaHostApiInfo const * a = Pa_GetHostApiInfo(d->hostApi);
    QString api = a ? QString::fromUtf8(a->name) : QString {"?"};
    api.remove("Windows ");
    return api + ": " + QString::fromUtf8(d->name).trimmed();
  }

  struct SndFifo                   //What the PortAudio callback hands to the input thread
  {
    QMutex mutex;
    std::vector<qint16> data;      //I,Q,I,Q...
    bool overflow {false};
  };

  int sndCallback(const void * in, void *, unsigned long frames, const PaStreamCallbackTimeInfo *,
                  PaStreamCallbackFlags, void * user)
  {
    auto * f = static_cast<SndFifo *>(user);
    if (!in) return paContinue;
    auto const * p = static_cast<const qint16 *>(in);
    QMutexLocker lock {&f->mutex};
    if (f->data.size() > 4u * 256000u) {       //Two seconds at the highest rate not taken: drop
      f->data.clear();
      f->overflow = true;
    }
    f->data.insert(f->data.end(), p, p + 2 * frames);
    return paContinue;
  }
}

QStringList SoundInThread::inputDevices()
{
  QStringList list;
  if (Pa_Initialize() != paNoError) return list;
  for (int id = 0; id < Pa_GetDeviceCount(); ++id) {
    QString const label = sndLabel(id);
    if (!label.isEmpty() && !list.contains(label)) list << label;
  }
  Pa_Terminate();
  return list;
}

//--------------------------------------------------------------- inputSoundCard()
// I/Q from a sound card through PortAudio: left channel I, right channel Q, 16 bits, at QMAP's
// I/Q rate.  The stream is taken to be ordinary baseband with the centre frequency at zero, as
// a TCI stream is, and goes into datcom_ in the same way (see inputTCI).
void SoundInThread::inputSoundCard()
{
  const int rate = qmap_runtime::activeRateHz();
  auto idle = [this] {while (!quitExecution) msleep(100);};
  if (Pa_Initialize() != paNoError) {
    setStatus("Sound card: PortAudio did not start");
    idle();
    return;
  }
  int dev = -1;
  for (int id = 0; id < Pa_GetDeviceCount(); ++id) {
    if (sndLabel(id) == m_sndDevice) {
      dev = id;
      break;
    }
  }
  SndFifo fifo;
  PaStream * stream = nullptr;
  if (dev < 0) {
    setStatus("Sound card: device '" + m_sndDevice + "' not found");
  } else {
    PaStreamParameters p {};
    p.device = dev;
    p.channelCount = 2;
    p.sampleFormat = paInt16;
    p.suggestedLatency = Pa_GetDeviceInfo(dev)->defaultHighInputLatency;
    PaError e = Pa_OpenStream(&stream, &p, nullptr, double(rate), paFramesPerBufferUnspecified,
                              paClipOff, sndCallback, &fifo);
    if (e == paNoError) e = Pa_StartStream(stream);
    if (e != paNoError) {
      setStatus(QString {"Sound card: %1 cannot be opened at %2 kHz (%3)"}
                .arg(m_sndDevice).arg(rate / 1000).arg(Pa_GetErrorText(e)));
      if (stream) Pa_CloseStream(stream);
      stream = nullptr;
    }
  }
  if (!stream) {
    idle();
    Pa_Terminate();
    return;
  }

  int ntr0=99;
  int k=0;
  int nhsym0=0;
  std::vector<qint16> buf;
  while (!quitExecution) {
    {
      QMutexLocker lock {&fifo.mutex};
      buf.swap(fifo.data);
      fifo.data.clear();
      if (fifo.overflow) {
        fifo.overflow = false;
        setStatus("Sound card: samples were lost (the computer is too busy)");
      }
    }
    const int iz = int(buf.size() / 2);            //IQ pairs
    if (iz == 0) {
      msleep(10);
      continue;
    }
    checkRate(iz, "Sound card");

    qint64 ms = QDateTime::currentMSecsSinceEpoch() % 86400000;
    int ntr = (ms/1000) % m_TRperiod;
// Reset buffer pointer and symbol number at start of minute
    if(ntr < ntr0 or !m_monitoring or m_TRperiod!=m_TRperiod0) {
      k=0;
      nhsym0=0;
      m_TRperiod0=m_TRperiod;
    }
    ntr0=ntr;

    if(m_monitoring) {
      m_nrx=-1;                    //One RF channel, r*4 data
      if ((k+iz) <= qmap_runtime::activeNsmax()) {
        const float gain = powf(10.0f, 0.05f * m_dB);
        float * d = reinterpret_cast<float *>(datcom_.d8) + 2*k;
        for (int i = 0; i < iz; ++i) {
          const float s = ((k+i) & 1) ? -gain : gain;
          d[2*i] = s * buf[2*i];
          d[2*i+1] = -s * buf[2*i+1];
        }
        if(m_swapIQ) swapIQ(k, k+iz);
        k += iz;
        datcom_.fcenter=m_sndCentre + m_fAdd;
      }
      m_hsym=(k-2048)/(rate*3/20);                           //0.15 s * rate
      if(m_hsym != nhsym0) {
        if(!m_dataSinkBusy) {
          m_dataSinkBusy=true;
          emit readyForFFT(k);         //Signal to compute new FFTs
        }
        nhsym0=m_hsym;
      }
    }
    buf.clear();
  }
  Pa_StopStream(stream);
  Pa_CloseStream(stream);
  Pa_Terminate();
}

void SoundInThread::setSwapIQ(bool b)
{
  m_swapIQ = b;
}

QString SoundInThread::statusText()
{
  QMutexLocker lock {&m_statusMutex};
  return m_status;
}

void SoundInThread::setStatus(const QString& text)
{
  QMutexLocker lock {&m_statusMutex};
  m_status = text;
}

// Compare the rate at which samples really arrive, measured over 10 s, with the rate QMAP is
// set to.  A Linrad datagram does not say its rate, and what the header of a TCI frame says
// need not be what arrives.  A mismatch is only reported (statusText), the samples are kept.
void SoundInThread::checkRate(int npairs, const char* source)
{
  qint64 const now = m_rateClock.elapsed();
  if (now - m_rateLast > 1000) {            //First samples, or after a gap: start over
    m_rateStart = now;
    m_rateCount = 0;
  } else {
    m_rateCount += npairs;
  }
  m_rateLast = now;
  if (now - m_rateStart < 10000) return;
  int const rate = qmap_runtime::activeRateHz();
  double const measured = 1000.0 * m_rateCount / (now - m_rateStart);
  bool const wrong = fabs(measured - rate) > 0.1 * rate;
  if (wrong) {
    setStatus(QString {"%1: samples arrive at %2 kHz, QMAP is set to %3 kHz"}
              .arg(source).arg(measured / 1000.0, 0, 'f', 0).arg(rate / 1000));
  } else if (m_rateWrong) {
    setStatus("");
  }
  m_rateWrong = wrong;
  m_rateStart = now;
  m_rateCount = 0;
}

// Exchange I and Q of the samples k0+1...k1 in datcom_ (mirrors the spectrum).
void SoundInThread::swapIQ(int k0, int k1)
{
  float * d = reinterpret_cast<float *>(datcom_.d8);
  for (int i = k0; i < k1; ++i) std::swap(d[2*i], d[2*i+1]);
}

void SoundInThread::setScale(qint32 n)
{
  m_dB=n;
}
void SoundInThread::setPort(int n)                              //setPort()
{
  if (isRunning()) return;
  this->m_udpPort=n;
}

void SoundInThread::setRate(double rate)                         //setRate()
{
  if (isRunning()) return;
  this->m_rate = rate;
}

void SoundInThread::setBufSize(unsigned n)                      //setBufSize()
{
  if (isRunning()) return;
  this->bufSize = n;
}

void SoundInThread::setFadd(double x)
{
  m_fAdd=x;
}


void SoundInThread::quit()                                       //quit()
{
  quitExecution = true;
}

void SoundInThread::setNetwork(bool b)                          //setNetwork()
{
  m_net = b;
}

void SoundInThread::setMonitoring(bool b)                    //setMonitoring()
{
  m_monitoring = b;
}

void SoundInThread::setNrx(int n)                              //setNrx()
{
  m_nrx = n;
}

int SoundInThread::nrx()
{
  return m_nrx;
}

int SoundInThread::mhsym()
{
  return m_hsym;
}

void SoundInThread::setPeriod(int n)
{
  m_TRperiod=n;
}

//--------------------------------------------------------------- inputUDP()
void SoundInThread::inputUDP()
{
  udpSocket = new QUdpSocket();
  if(!udpSocket->bind(m_udpPort,QUdpSocket::ShareAddress) )
  {
    emit error(tr("UDP Socket bind failed."));
    return;
  }

  // Set this socket's total buffer space for received UDP packets
  // (the same time span of data as at 96 kHz, whatever the rate)
  udpSocket->setSocketOption (QUdpSocket::ReceiveBufferSizeSocketOption,
                              141600 * (qmap_runtime::activeRateHz() / 96000.0));

  bool qe = quitExecution;
  LinradPacketBuffer<8192> b;      //Room for the largest possible datagram (65507 bytes)
  bool warned_invalid_packet = false;
  bool warned_unsupported_encoding = false;

  int ntr0=99;
  int k=0;
  int nsec;
  int ntr;
  int nhsym0=0;

  // Main loop for input of UDP packets over the network:
  while (!qe) {
    qe = quitExecution;
    if (qe) break;
    if (!udpSocket->hasPendingDatagrams()) {
//      msleep(2);                  // Sleep if no packet available
      QObject().thread()->usleep(2000);
    } else {
      int const iz = b.receive (*udpSocket, false);
      if (!iz) {
        if (!warned_invalid_packet) {
          qWarning() << "Invalid Linrad UDP packet";
          warned_invalid_packet = true;
        }
        continue;
      }

      qint64 ms = QDateTime::currentMSecsSinceEpoch() % 86400000;
      nsec = ms/1000;             // Time according to this computer
      ntr = nsec % m_TRperiod;

// Reset buffer pointer and symbol number at start of minute
      if(ntr < ntr0 or !m_monitoring or m_TRperiod!=m_TRperiod0) {
        k=0;
        nhsym0=0;
        m_TRperiod0=m_TRperiod;
      }

      ntr0=ntr;

      // Keep period tracking active while unsupported audio is discarded.
      if (b.nrx != 1 && b.nrx != -1) {
        if (!warned_unsupported_encoding) {
          qWarning() << "Unsupported Linrad encoding" << int (b.nrx)
                     << "in QMAP; select single-channel Linrad output.";
          warned_unsupported_encoding = true;
        }
        continue;
      }

      if(m_monitoring) {
        m_nrx=b.nrx;
        checkRate(iz, "UDP");

        // If buffer will not overflow, move data into datcom_
        if ((k+iz) <= qmap_runtime::activeNsmax()) {
          int nsam=-1;
          int const k0=k;
          qmap_set_npairs_active(iz);
          recvpkt_(&nsam, &b.iblk, &b.nrx, &k, b.d8, b.d8, &m_dB);
          if(m_swapIQ) swapIQ(k0, k);
          datcom_.fcenter=b.cfreq + m_fAdd;
        }
        m_hsym=(k-2048)/(qmap_runtime::activeRateHz()*3/20);   //0.15 s * rate = 14400 at 96 kHz
        if(m_hsym != nhsym0) {
          if(!m_dataSinkBusy) {
            m_dataSinkBusy=true;
            emit readyForFFT(k);         //Signal to compute new FFTs
          }
          nhsym0=m_hsym;
        }
      }
    }
  }
  delete udpSocket;
}

//--------------------------------------------------------------- inputTCI()
// I/Q from the TCI server of an Expert Electronics SDR (ExpertSDR2/3, Thetis): a WebSocket
// carrying text commands "name:arg,arg;" and binary frames with a 64-byte header followed by
// float32 I,Q pairs.  The samples go into datcom_ under the same rules as in inputUDP().
void SoundInThread::inputTCI()
{
  const int rate = qmap_runtime::activeRateHz();
  const quint32 rx = m_tciReceiver;
  const QUrl url {"ws://" + m_tciServer};

  QWebSocket ws;
  QEventLoop loop;
  QTimer tick;                     //Quit requests, reconnection and stalled streams
  bool connected = false;
  bool ready = false;              //Server has sent "ready;" and the stream was asked for
  bool channelsField = false;      //Protocol >= 1.9: the frame header says how many channels
  bool haveCentre = false;         //Centre frequency known from "dds:"
  double centreMHz = 0.0;
  int retry = 0;                   //Ticks until the next connection attempt
  int idle = 0;                    //Ticks since the last usable frame
  int closing = 0;

  int ntr0=99;
  int k=0;
  int nhsym0=0;

  auto startStream = [&] {
    ws.sendTextMessage(QString {"iq_samplerate:%1;"}.arg(rate));
    if (!haveCentre) ws.sendTextMessage(QString {"dds:%1;"}.arg(rx));     //Ask for it
    ws.sendTextMessage(QString {"vfo:%1,0;"}.arg(rx));                    //For the frequency shown
    ws.sendTextMessage(QString {"iq_start:%1;"}.arg(rx));
  };
  auto wrongRate = [&] (quint32 serverRate) {
    setStatus(QString {"TCI: server sends I/Q at %1 kHz, QMAP is set to %2 kHz"}
              .arg(serverRate / 1000.0).arg(rate / 1000));
  };

  connect(&ws, &QWebSocket::connected, [&] {
    connected = true;
    setStatus("TCI: connected, waiting for the server to be ready");
  });

  connect(&ws, QOverload<QAbstractSocket::SocketError>::of(&QWebSocket::error), [&] (QAbstractSocket::SocketError) {
    if (!connected) setStatus("TCI: no connection to " + m_tciServer + " (" + ws.errorString() + ")");
  });

  connect(&ws, &QWebSocket::disconnected, [&] {     //Also comes after a failed attempt to connect
    if (connected) setStatus("TCI: connection to " + m_tciServer + " lost");
    connected = false;
    ready = false;
    haveCentre = false;
    m_vfoMHz = 0.0;
    retry = 20;                    //Try again in 2 s
    if (quitExecution) loop.quit();
  });

  connect(&ws, &QWebSocket::textMessageReceived, [&] (const QString& text) {
    for (auto const& cmd : text.split(';', Qt::SkipEmptyParts)) {
      QString const name = cmd.section(':', 0, 0).trimmed().toLower();
      QStringList const args = cmd.section(':', 1).split(',');
      if (name == "protocol") {
        channelsField = args.size() > 1 && TciStream::protocol_has_channels(args.at(1).trimmed());
      } else if (name == "dds" && args.size() > 1 && args.at(0).toUInt() == rx) {
        bool ok;
        double const hz = args.at(1).toDouble(&ok);
        if (ok && hz > 0.0) {
          centreMHz = 1.0e-6 * hz;
          haveCentre = true;
        }
      } else if (name == "vfo" && args.size() > 2 && args.at(0).toUInt() == rx
                 && args.at(1).trimmed() == "0") {     //VFO A, the one DUBX shows
        bool ok;
        double const hz = args.at(2).toDouble(&ok);
        if (ok && hz > 0.0) m_vfoMHz = 1.0e-6 * hz;
      } else if (name == "ready") {
        ready = true;
        idle = 0;
        startStream();
        setStatus(QString {"TCI: waiting for I/Q data of receiver %1"}.arg(rx));
      } else if (name == "iq_samplerate" && ready) {
        // The answer to our request; a server that cannot do the rate answers with its own
        if (args.at(0).toInt() != rate) wrongRate(args.at(0).toUInt());
        else setStatus(QString {"TCI: waiting for I/Q data of receiver %1"}.arg(rx));
      }
    }
  });

  connect(&ws, &QWebSocket::binaryMessageReceived, [&] (const QByteArray& frame) {
    auto const * h = TciStream::header(frame);
    if (!ready || !h || h->type != TciStream::IqStream || h->receiver != rx) return;
    if (h->sampleRate != quint32(rate)) {
      wrongRate(h->sampleRate);
      return;
    }
    if (h->format != TciStream::Float32Format || h->codec != TciStream::UncompressedCodec
        || TciStream::channel_count(*h, channelsField) != 2u || h->length == 0u || h->length % 2u
        || quint64(frame.size()) < TciStream::HeaderSize + quint64(h->length) * sizeof(float)) {
      setStatus(QString {"TCI: unusable I/Q frame (format %1, codec %2, %3 channels, %4 values in %5 bytes)"}
                .arg(h->format).arg(h->codec).arg(h->channels).arg(h->length).arg(frame.size()));
      return;
    }
    if (!haveCentre) {
      setStatus(QString {"TCI: waiting for the centre frequency (dds) of receiver %1"}.arg(rx));
      return;
    }
    idle = 0;
    if (!m_rateWrong) setStatus("");
    const int iz = h->length / 2;  //IQ pairs in this frame
    checkRate(iz, "TCI");

    qint64 ms = QDateTime::currentMSecsSinceEpoch() % 86400000;
    int ntr = (ms/1000) % m_TRperiod;

// Reset buffer pointer and symbol number at start of minute
    if(ntr < ntr0 or !m_monitoring or m_TRperiod!=m_TRperiod0) {
      k=0;
      nhsym0=0;
      m_TRperiod0=m_TRperiod;
    }
    ntr0=ntr;

    if(m_monitoring) {
      m_nrx=-1;                    //One RF channel, r*4 data
      // If buffer will not overflow, move data into datcom_
      if ((k+iz) <= qmap_runtime::activeNsmax()) {
        // Full scale is 1.0 in TCI and 32768 in the 16-bit data QMAP's levels are made for.
        // QMAP wants Linrad's layout (see mapsim.f90): the centre frequency at half the sample
        // rate, not at zero, and the opposite sense of rotation.  A TCI stream is taken to be
        // ordinary baseband, I + jQ with the centre (dds) at zero, so every second sample
        // changes sign and Q is negated.
        const float gain = 32768.0f * powf(10.0f, 0.05f * m_dB);
        const float * p = TciStream::float_payload(frame);
        float * d = reinterpret_cast<float *>(datcom_.d8) + 2*k;
        for (int i = 0; i < iz; ++i) {
          const float s = ((k+i) & 1) ? -gain : gain;
          d[2*i] = s * p[2*i];
          d[2*i+1] = -s * p[2*i+1];
        }
        if(m_swapIQ) swapIQ(k, k+iz);
        k += iz;
        datcom_.fcenter=centreMHz + m_fAdd;
      }
      m_hsym=(k-2048)/(rate*3/20);                           //0.15 s * rate
      if(m_hsym != nhsym0) {
        if(!m_dataSinkBusy) {
          m_dataSinkBusy=true;
          emit readyForFFT(k);         //Signal to compute new FFTs
        }
        nhsym0=m_hsym;
      }
    }
  });

  connect(&tick, &QTimer::timeout, [&] {
    auto const state = ws.state();
    if (quitExecution) {
      // Stop the stream and close; disconnected() ends the loop, or give up after 1 s
      if (state == QAbstractSocket::ConnectedState && !closing) {
        if (ready) ws.sendTextMessage(QString {"iq_stop:%1;"}.arg(rx));
        ws.close();
      } else if (state == QAbstractSocket::UnconnectedState || closing >= 10) {
        loop.quit();
      }
      ++closing;
      return;
    }
    if (state == QAbstractSocket::UnconnectedState) {
      if (!url.isValid() || url.host().isEmpty() || url.port() <= 0) {
        setStatus("TCI: server must be given as host:port, not '" + m_tciServer + "'");
      } else if (--retry <= 0) {
        if (statusText().isEmpty()) setStatus("TCI: connecting to " + m_tciServer);
        retry = 20;
        ws.open(url);
      }
    } else if (ready && ++idle >= 30) {
      // Nothing usable for 3 s: say so (unless a better reason is already shown) and ask again
      idle = 0;
      if (statusText().isEmpty())
        setStatus(QString {"TCI: waiting for I/Q data of receiver %1"}.arg(rx));
      startStream();
    }
  });
  tick.start(100);
  loop.exec();
  ws.abort();
  m_vfoMHz = 0.0;
}
