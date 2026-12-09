#ifndef DUBX_FILE_NAMES_HPP__
#define DUBX_FILE_NAMES_HPP__

// DUBX file names (dub39): the files the program keeps for the operator are named
// dubx_..., no longer wsjtx_...  The first start of dub39 copies the old files of this
// instance to their new names; the old files stay as they are, so that dub38 still finds
// its logbook, plans and settings when the operator goes back to it.  Until a file could
// be copied the program keeps using it under its old name, so that no QSO of the ADIF log
// is ever lost or split in two.
//
// Settings (file, folder, keys), shared-memory keys and the UDP protocol are not
// touched: only plain files.

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QVariant>
#include <QString>
#include <QStringList>

namespace DubxFileNames
{
  // A file under its new name and the name it had before dub39
  struct Name
  {
    char const * current;
    char const * old;
  };

  constexpr Name adif_log {"dubx_log.adi", "wsjtx_log.adi"};
  constexpr Name text_log {"dubx.log", "wsjtx.log"};
  constexpr Name fft_wisdom {"dubx_wisdom.dat", "wsjtx_wisdom.dat"};
  constexpr Name syslog {"dubx_syslog.log", "wsjtx_syslog.log"};
  constexpr Name log_config {"dubx_log_config.ini", "wsjtx_log_config.ini"};
  constexpr char const * syslog_month_pattern {"logs/dubx_syslog_%Y-%m.log"};

  QString adopt (QDir const& dir, QString const& old_name, QString const& new_name,
                 bool keep_on_conflict = true);

  namespace detail
  {
    // dubx_syslog.log -> dubx_syslog_previous.log, dubx_syslog_previous_2.log, ...
    inline QString free_name (QDir const& dir, QString const& name)
    {
      QFileInfo const info {name};
      auto const base = info.completeBaseName () + "_previous";
      auto const suffix = info.suffix ().isEmpty () ? QString {} : "." + info.suffix ();
      auto const folder = info.path () == "." ? QString {} : info.path () + "/";
      auto candidate = folder + base + suffix;
      for (int n = 2; QFileInfo::exists (dir.absoluteFilePath (candidate)) && n < 1000; ++n)
        {
          candidate = folder + base + "_" + QString::number (n) + suffix;
        }
      return candidate;
    }

    inline QString native (QDir const& dir, QString const& name)
    {
      return QDir::toNativeSeparators (dir.absoluteFilePath (name));
    }
  }

  // The name to use in dir: the new one, unless only the old file is there (a rename
  // that failed, or a folder outside the data folder that was never migrated).
  inline QString pick (QDir const& dir, Name const& name)
  {
    QString const current {name.current};
    if (QFileInfo::exists (dir.absoluteFilePath (current))) return current;
    QString const old {name.old};
    return QFileInfo::exists (dir.absoluteFilePath (old)) ? old : current;
  }

  inline QString pick_path (QDir const& dir, Name const& name)
  {
    return dir.absoluteFilePath (pick (dir, name));
  }

  // Copies dir/old to dir/new once: when the old file is there and the new one is not.
  // The old file is left as it is (dub38 goes on using it).  A new file that is already
  // there wins and nothing is done, so a later start never copies over it.  When the copy
  // fails the program goes on with the old file (pick () finds it).  Returns a line
  // describing what happened, empty when there was nothing to do.
  inline QString adopt (QDir const& dir, QString const& old_name, QString const& new_name, bool)
  {
    auto const from = dir.absoluteFilePath (old_name);
    if (!QFileInfo {from}.isFile ()) return {};
    auto const to = dir.absoluteFilePath (new_name);
    if (QFileInfo::exists (to)) return {};
    QFile file {from};
    if (file.copy (to))
      {
        return QString {"File names: %1 copied to %2, the old file is left as it is"}
          .arg (detail::native (dir, old_name), QFileInfo {to}.fileName ());
      }
    QFile::remove (to);                 // no half copy under the new name
    return QString {"File names: %1 kept under its old name, copy failed: %2"}
      .arg (detail::native (dir, old_name), file.errorString ());
  }

  // Before the event log is opened: the event log, its monthly archives and the event
  // log configuration.  Returns lines for the event log (written once it is open).
  inline QStringList migrate_before_logging (QDir const& app_data, QDir const& config)
  {
    QStringList lines;
    auto add = [&lines] (QString const& line) { if (!line.isEmpty ()) lines << line; };
    // The event log: the history goes on in the new file
    add (adopt (app_data, syslog.old, syslog.current));
    QDir const logs {app_data.absoluteFilePath ("logs")};
    if (logs.exists ())
      {
        static QRegularExpression const month {R"(^wsjtx_syslog_(.*)$)"};
        for (auto const& name : logs.entryList ({"wsjtx_syslog_*"}, QDir::Files))
          {
            add (adopt (logs, name, "dubx_syslog_" + month.match (name).captured (1)));
          }
      }
    // The event log configuration of the diagnostic mode: a new one wins over an old one
    for (auto const& dir : {app_data, config})
      {
        add (adopt (dir, log_config.old, log_config.current));
      }
    return lines;
  }

  // Once this instance holds its lock (no other copy of it is running), before the
  // settings and the logbook are read: the ADIF log, the text log and the FFT wisdom.
  // settings_file is the instance's .ini: when a value in it names the old ADIF log
  // (an explicitly chosen log, a history source or an alias) that file keeps its name.
  inline QStringList migrate_data (QDir const& data_dir, QString const& settings_file)
  {
    QStringList lines;
    auto add = [&lines] (QString const& line) { if (!line.isEmpty ()) lines << line; };

    // The ADIF log goes first and alone decides nothing else: a log the settings name by
    // its path keeps that name, whatever happens to the rest.
    auto const old_adif = data_dir.absoluteFilePath (adif_log.old);
    bool named_in_settings = false;
    if (QFileInfo {old_adif}.isFile ())
      {
        if (QFileInfo::exists (settings_file))
          {
            // read through QSettings: the file escapes non-ASCII paths
            QSettings const ini {settings_file, QSettings::IniFormat};
            auto const wanted = QDir::cleanPath (QDir::fromNativeSeparators (old_adif));
            for (auto const& key : ini.allKeys ())
              {
                auto const value = ini.value (key);
                auto const texts = value.type () == QVariant::StringList ? value.toStringList ()
                                                                          : QStringList {value.toString ()};
                for (auto const& text : texts)
                  {
                    // a path in a value, or a value relative to the data folder (as AdifLogFile may be)
                    auto const resolved = QDir::cleanPath (data_dir.absoluteFilePath (text.trimmed ()));
                    if (QDir::fromNativeSeparators (text).contains (wanted, Qt::CaseInsensitive)
                        || (!text.trimmed ().isEmpty () && 0 == resolved.compare (wanted, Qt::CaseInsensitive)))
                      {
                        named_in_settings = true;
                      }
                  }
              }
          }
      }
    if (named_in_settings)
      {
        add (QString {"File names: %1 kept under its old name, the settings name it"}
             .arg (QDir::toNativeSeparators (old_adif)));
      }
    else
      {
        add (adopt (data_dir, adif_log.old, adif_log.current));
      }
    add (adopt (data_dir, text_log.old, text_log.current));
    // The FFT plans: without them the first decode of a mode plans its transforms anew,
    // which takes up to a minute
    add (adopt (data_dir, fft_wisdom.old, fft_wisdom.current));
    return lines;
  }
}

#endif
