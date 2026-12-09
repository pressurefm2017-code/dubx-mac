#include "USStates.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

#include <QFile>
#include <QMutexLocker>
#include <QtConcurrent/QtConcurrentRun>

#include "Radio.hpp"

#include "moc_USStates.cpp"

namespace
{
  int constexpr call_width = 10;            // longer calls are left out
  int constexpr record_width = call_width + 2;

  // a call, upper case and space padded to call_width, as stored
  QByteArray key (QString const& call)
  {
    auto k = call.trimmed ().toUpper ().toLatin1 ();
    if (k.size () > call_width) return {};
    return k.leftJustified (call_width, ' ');
  }
}

USStates& USStates::instance ()
{
  static USStates states;
  return states;
}

std::shared_ptr<QByteArray const> USStates::read (QString const& path)
{
  QFile file {path};
  if (!file.open (QIODevice::ReadOnly)) return {};
  std::vector<QByteArray> records;
  records.reserve (1600000);
  while (!file.atEnd ())
    {
      auto const line = file.readLine ().trimmed ();
      auto const tab = line.indexOf ('\t');
      if (tab < 3 || tab > call_width || line.size () - tab - 1 != 2) continue;   // "CALL<TAB>ST" only
      auto const state = line.mid (tab + 1).toUpper ();
      if (!std::isalpha (static_cast<unsigned char> (state[0])) || !std::isalpha (static_cast<unsigned char> (state[1])))
        continue;
      records.push_back (line.left (tab).toUpper ().leftJustified (call_width, ' ') + state);
    }
  std::sort (records.begin (), records.end ());
  records.erase (std::unique (records.begin (), records.end (), [] (QByteArray const& a, QByteArray const& b) {
        return a.left (call_width) == b.left (call_width);    // one state a call: the first
      }), records.end ());
  auto table = std::make_shared<QByteArray> ();
  table->reserve (int (records.size ()) * record_width);
  for (auto const& r : records) table->append (r);
  return table;
}

void USStates::load (QString const& path)
{
  if (!QFile::exists (path)) return;
  QtConcurrent::run ([this, path] {
      auto table = read (path);
      if (!table) return;
      {
        QMutexLocker lock {&mutex_};
        table_ = table;
      }
      Q_EMIT changed ();          // (queued to the receivers' threads)
    });
}

std::shared_ptr<QByteArray const> USStates::table () const
{
  QMutexLocker lock {&mutex_};
  return table_;
}

int USStates::size () const
{
  auto const t = table ();
  return t ? t->size () / record_width : 0;
}

QString USStates::state (QString const& call) const
{
  auto const t = table ();
  if (!t || t->isEmpty ()) return {};
  int const n = t->size () / record_width;
  auto const* data = t->constData ();
  auto find = [&] (QByteArray const& k) -> QString {
    if (k.isEmpty ()) return {};
    int lo = 0, hi = n;                      // first record not below k
    while (lo < hi)
      {
        int const mid = (lo + hi) / 2;
        if (std::memcmp (data + mid * record_width, k.constData (), call_width) < 0) lo = mid + 1; else hi = mid;
      }
    if (lo < n && !std::memcmp (data + lo * record_width, k.constData (), call_width))
      return QString::fromLatin1 (data + lo * record_width + call_width, 2);
    return {};
  };
  auto s = find (key (call));
  if (s.isEmpty ()) s = find (key (Radio::base_callsign (call)));    // K1ABC/4 is K1ABC's
  return s;
}
