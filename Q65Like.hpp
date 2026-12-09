#ifndef Q65_LIKE_HPP_
#define Q65_LIKE_HPP_

#include <QString>

// DUB is a sibling of Q65: same 77-bit messages, QSO sequencing, averaging and
// display conventions.  True for the modes that share that operating behaviour.
inline bool isQ65Like (QString const& mode)
{
  return mode == QLatin1String ("Q65") || mode == QLatin1String ("DUB");
}

#endif
