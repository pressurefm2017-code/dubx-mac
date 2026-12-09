#ifndef US_STATES_HPP_
#define US_STATES_HPP_

#include <memory>

#include <QObject>
#include <QByteArray>
#include <QMutex>
#include <QString>

// US callsign -> state (two letters, as in the ADIF STATE field), from callsign_states.tsv
// (lines "CALL<TAB>ST", downloaded in Settings > Colors; after WS 3.2.1). One table for the
// program, read in the background and then only looked up, from any thread.
// (WS kept 1.5 million QStrings and searched linearly on a miss; here 12-byte sorted records.)
class USStates final
  : public QObject
{
  Q_OBJECT

public:
  static USStates& instance ();
  static QString file_name () {return QStringLiteral ("callsign_states.tsv");}

  void load (QString const& path);          // in the background; changed () when done
  QString state (QString const& call) const; // empty when not known
  int size () const;

  Q_SIGNAL void changed () const;

private:
  USStates () = default;
  static std::shared_ptr<QByteArray const> read (QString const& path);
  std::shared_ptr<QByteArray const> table () const;

  mutable QMutex mutex_;
  std::shared_ptr<QByteArray const> table_;
};

#endif
