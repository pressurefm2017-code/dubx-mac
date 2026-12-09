// ---------------------------------------------------------------------------------------------
// The responsive layout of the DUBX main window
//
// The window's size, in logical pixels (so a display scale of 125 % or 150 % simply lands in a
// smaller class), puts the layout in one width class and one height class.  Each class has its
// own arrangement; as room shrinks the controls regroup instead of being squeezed:
//
//   width   Wide    >= 1600  everything in full: the levels rail with its caption and dB scale
//           Normal  >= 1200  as Wide; beside a two-column QSO panel the rail is slim
//           Compact >=  960  slim rail (the bar, its reading and the Pwr slider); the modes in
//                            two even rows; "Menus", Erase, Clear Avg and the echo average move
//                            into More, so the action bar stays one row
//           Narrow  <   960  Auto CQ and Auto Call move into More as well
//
//   height  Tall    >=  940  the QSO panel in one column: station, messages, frequencies
//           Medium  >=  800  the QSO panel is too high for the window.  Normal and Wide: two
//                            columns (station and frequencies | messages).  Compact and Narrow
//                            have no width for two: the panel gets two pages, "QSO" (station,
//                            Rx/Tx frequencies, report: the page in view) and "Transmit" (the
//                            messages), not a scroll bar
//           Short   >=  720  the waterfall's controls fold as well ("Waterfall controls" in
//                            More, or the named box on the strip under the plot, opens them):
//                            the plot keeps its height, it never goes on its own
//           Low     <   720  the captions of the action bar, the title of the QSO panel and the
//                            strip of the waterfall's box go, the gaps close up
//
//   waterfall  its controls (set once a session) are folded in a new profile.  They open in the
//           window where their rows take a third of the centre at most; in a narrower centre
//           the box opens them in a panel over the window, which closes like a menu.  Until
//           the operator moves the handle between waterfall and decodes the split follows the
//           window: the plot has 42 % of a low centre, half from 560 px (applyDefaultSplit)
//
//   centre  the decodes card narrower than 640 px: the decode filters (Early decode, CQ only,
//           BP) move into More, DUB's Wideband switch stays; and two decode panes in it
//           become tabs (a dot marks the tab that got new text while the other was in view)
//
// The classes are drawn for DUB; the QSO controls of other modes are higher (Q65) or lower,
// so three things follow the panel's real height (checkQsoFit), each with its own margin:
//   - Medium and Short: the room left under the two columns, or under the pages, takes the
//     second decode pane (the messages with my call, beside the QSO they belong to); the
//     first pane then has the whole centre and there are no tabs;
//   - a first page still too high for the window gives the station a page of its own
//     ("Station" | "QSO" | "Transmit"; the page with the frequencies stays in view);
//   - Tall: a column too high for the window is arranged as in Medium, and comes back when
//     the window grows.
//
// The folding order is what an operator needs least first: what is set once a session (Menus,
// the waterfall's settings), then what is used between QSOs (Erase, Clear Avg, the automatic
// CQ and call boxes, the decode filters).  What a QSO needs stays in the window at every
// size: the frequency, the band, the modes, the Rx/Tx frequencies, Monitor, Stop, Decode,
// Enable Tx, Halt Tx and Tune, the period bar and the decodes (the messages are one tab away
// in a paged panel).  A folded control is the same widget, moved into the More panel (a
// pop-up over the action bar) and moved back when there is room.
//
// A class changes only when the size has passed a breakpoint by `classMargin' pixels
// (hysteresis: nothing flickers while a window edge is dragged across it); the re-arrangement
// is done once per change, from a single-shot timer, and with animations on (DubxAnimations)
// the old picture fades out over the new one.  Nothing scrolls down to about 820 x 560;
// below that the scroll areas take over, as before.
// ---------------------------------------------------------------------------------------------
#include "DubxShell.hpp"

#include <QSpinBox>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QTabBar>
#include <QRadioButton>
#include <QToolButton>
#include <QIcon>
#include <QTextDocument>
#include <QTextEdit>


#include <QAction>
#include <QActionGroup>
#include <QBoxLayout>
#include <QGuiApplication>
#include <QScreen>
#include <cstdio>
#include <QDebug>
#include <QCheckBox>
#include <QComboBox>
#include <QHash>
#include <QTabWidget>
#include <algorithm>
#include <type_traits>
#include <functional>
#include <QEvent>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QStatusBar>
#include <QPainter>
#include <QStyleOption>
#include <QStyleOptionGroupBox>
#include <QSizeGrip>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>

#include "DubxFlowLayout.hpp"
#include "DubxStatusNote.hpp"
#include "DubxTheme.hpp"
#include "widegraph.h"
#include "tests/ui/DubxLayoutAudit.hpp"

namespace
{
  char const * const settingsGroup = "Common";
  char const * const splitterKey = "DubxCentreSplitter";
  char const * const wfFoldedKey = "DubxWfControlsFolded";

  // the breakpoints (logical pixels of the main window; see the top of the file)
  int const widthBreaks[] = {960, 1200, 1600};     // Narrow | Compact | Normal | Wide
  int const heightBreaks[] = {720, 800, 940};      // Low | Short | Medium | Tall
  int const classMargin = 16;                      // hysteresis around a breakpoint
  int const decodeTabsBelow = 640;                 // the decodes card: tabs under this width,
  int const decodePanesFrom = 680;                 // side by side again from this one

  // the class of `value': a breakpoint moves away from the class the layout is in, so the
  // class changes only when the size has clearly passed it
  template<int N>
  int classify (int value, int const (&breaks)[N], int current, int margin)
  {
    int result = 0;
    for (int i = 0; i < N; ++i)
      {
        int const edge = current < 0 ? breaks[i] : current > i ? breaks[i] - margin : breaks[i] + margin;
        if (value >= edge) result = i + 1;
      }
    return result;
  }

  // Take a widget or a child layout out of whatever layout holds it now.
  void detach (QLayout * from, QObject * what)
  {
    if (!from) return;
    for (int i = 0; i < from->count (); ++i)
      {
        auto * item = from->itemAt (i);
        if (item->widget () == what || item->layout () == what)
          {
            from->takeAt (i);
            if (item->layout () != what) delete item;   // a layout is its own item
            return;
          }
        if (item->layout ()) detach (item->layout (), what);
      }
  }

  // the layout inside `in' (at any depth) that holds `w' directly
  QLayout * parentLayoutOf (QLayout * in, QObject * w)
  {
    if (!in) return nullptr;
    for (int i = 0; i < in->count (); ++i)
      {
        auto * item = in->itemAt (i);
        if (item->widget () == w || item->layout () == w) return in;
        if (auto * found = parentLayoutOf (item->layout (), w)) return found;
      }
    return nullptr;
  }
}

DubxShell::DubxShell (QMainWindow * window, WideGraph * wideGraph, QSettings * settings, Parts const& parts)
  : QObject {window}
  , m_window {window}
  , m_parts (parts)
  , m_wideGraph {wideGraph}
  , m_settings {settings}
{
  m_settings->beginGroup (settingsGroup);
  m_waterfall = waterfallFromString (m_settings->value (DubxTheme::waterfallKey (), "top").toString ());
  m_wfControlsFolded = m_settings->value (wfFoldedKey, false).toBool ();
  m_settings->endGroup ();
}

DubxShell::~DubxShell () = default;

QString DubxShell::toString (Waterfall w)
{
  switch (w)
    {
    case Waterfall::Bottom: return "bottom";
    case Waterfall::Window: return "window";
    default: return "top";
    }
}

DubxShell::Waterfall DubxShell::waterfallFromString (QString const& s)
{
  if (s == "bottom") return Waterfall::Bottom;
  if (s == "window") return Waterfall::Window;
  return Waterfall::Top;
}

QWidget * DubxShell::card (char const * name, QLayout * content, QWidget * parent)
{
  auto * w = new QWidget {parent};
  w->setObjectName (name);
  w->setAttribute (Qt::WA_StyledBackground);
  if (content) w->setLayout (content);
  return w;
}

void DubxShell::build ()
{
  if (m_built || !DubxTheme::modern ()) return;
  auto * central = m_window->centralWidget ();
  auto * centralLayout = qobject_cast<QBoxLayout *> (central ? central->layout () : nullptr);
  auto& p = m_parts;
  auto * decodesSplitter = p.decodesSplitter;
  auto * decodeOptions = p.decodeOptions;
  m_lowerPanel = p.lowerPanel;
  auto * lowerLayout = m_lowerPanel ? m_lowerPanel->layout () : nullptr;
  auto * bandButtons = p.bandButtons;
  auto * actions = p.actions;
  auto * grid = p.grid;
  auto * dialFreq = p.dialFreq;
  auto * utc = p.utc;
  auto * bandControls = p.bandControls;
  auto * modeButtons = p.modeButtons;
  auto * dxControls = p.dxControls;
  auto * stack = p.stack;
  auto * meterColumn = p.meterColumn;
  auto * driveLabel = p.driveLabel;
  auto * drive = p.drive;
  auto * qsoRow = p.qsoRow;
  if (!centralLayout || !decodesSplitter || !decodeOptions || !m_lowerPanel || !lowerLayout
      || !bandButtons || !actions || !grid || !dialFreq || !utc || !bandControls || !modeButtons
      || !dxControls || !stack || !meterColumn || !driveLabel || !drive || !modeButtons->layout ()
      || !bandControls->layout ())
    {
      qWarning ("DubxShell: main window widgets not found, keeping the classic layout");
      return;
    }
  auto * driveColumn = parentLayoutOf (grid, drive);

  // the controls of the action row, by name (the row also holds the Auto CQ / Auto Call /
  // Early decode boxes that the main window puts there)
  QHash<QString, QWidget *> action;
  QList<QWidget *> actionWidgets;
  std::function<void (QLayout *)> collect = [&] (QLayout * l) {
    for (int i = 0; l && i < l->count (); ++i)
      {
        auto * item = l->itemAt (i);
        if (auto * w = item->widget ())
          {
            action[w->objectName ()] = w;
            actionWidgets << w;
          }
        else collect (item->layout ());
      }
  };
  collect (actions);
  auto named = [central] (QWidget * in, char const * name) -> QWidget * {
    return (in ? in : central)->findChild<QWidget *> (name);
  };
  auto * autoCq = named (m_window, "autoCqCheck");
  auto * autoCall = named (m_window, "autoCallCheck");
  auto * early = named (m_window, "dubEarlyCheck");
  auto * autoBoxes = autoCq ? autoCq->parentWidget () : nullptr;
  auto * cqOnly = named (bandControls, "cbCQonly");
  auto * bypass = named (bandControls, "cbBypass");
  auto * wideSwitch = named (bandControls, "dubWideModeSwitch");
  auto * readFreq = named (bandControls, "readFreq");
  auto * logQso = action.value ("logQSOButton");
  auto * menus = action.value ("cbMenus");
  auto * lookupRow = parentLayoutOf (dxControls->layout (), named (dxControls, "lookupButton"));

  // ---- take everything out of the classic layouts
  detach (centralLayout, decodesSplitter);
  detach (centralLayout, decodeOptions);
  detach (lowerLayout, bandButtons);
  detach (lowerLayout, actions);
  for (auto * w : actionWidgets) detach (actions, w);
  for (auto * w : {dialFreq, utc, bandControls, modeButtons, dxControls, stack})
    detach (grid, w);
  detach (grid, meterColumn);
  if (driveColumn && driveColumn != grid) detach (grid, driveColumn);
  else
    {
      detach (grid, driveLabel);
      detach (grid, drive);
      driveColumn = nullptr;
    }
  // the decode filters leave the band box for the decodes card; their emptied row takes no room
  auto * bandLayout = bandControls->layout ();
  for (auto * w : {cqOnly, bypass, wideSwitch}) if (w) detach (bandLayout, w);
  std::function<void (QLayout *)> flatten = [&] (QLayout * l) {
    for (int i = 0; l && i < l->count (); ++i)
      {
        auto * item = l->itemAt (i);
        if (auto * spacer = item->spacerItem ()) spacer->changeSize (0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
        flatten (item->layout ());
      }
    if (l) l->setContentsMargins (0, 0, 0, 0);
  };
  flatten (bandLayout);
  bandLayout->setSpacing (6);
  bandLayout->invalidate ();

  // the whole layout sits in a scroll area: when the screen (at a large display scale) is
  // smaller than the layout's least size, it scrolls instead of squeezing controls together
  m_content = new QWidget {central};
  m_content->setObjectName ("dubxContent");
  auto * contentLayout = new QVBoxLayout {m_content};
  contentLayout->setContentsMargins (0, 0, 0, 0);
  contentLayout->setSpacing (8);

  // ---- header: frequency, band and mode
  auto * headerLayout = new QHBoxLayout;
  headerLayout->setContentsMargins (12, 4, 12, 4);
  headerLayout->setSpacing (12);
  m_header = card ("dubxHeader", headerLayout, m_content);
  headerLayout->addWidget (dialFreq, 0, Qt::AlignVCenter);
  headerLayout->addWidget (separator (m_header));
  if (readFreq)
    {
      // the rig control status: a lamp the height of the band box
      readFreq->setProperty ("dubxStatusLamp", true);
      readFreq->setSizePolicy (QSizePolicy::Fixed, QSizePolicy::Fixed);
    }
  if (auto * band = bandControls->findChild<QComboBox *> ("bandComboBox"))
    {
      // room for a typed frequency ("144.174 000"), not just "20m"
      band->setMinimumContentsLength (9);
    }
  headerLayout->addWidget (bandControls, 0, Qt::AlignVCenter);
  headerLayout->addWidget (separator (m_header));
  headerLayout->addWidget (modeButtons, 0, Qt::AlignVCenter);
  // the band buttons (View > Band buttons) in as many rows as the width needs
  auto * bandHolder = new QWidget {m_header};
  bandHolder->setObjectName ("dubxBandButtons");
  auto * bandFlow = new DubxFlowLayout {bandHolder, 4, 4};
  bandFlow->setUniform (true);
  {
    struct Cell {int row, column; QWidget * w;};
    QList<Cell> cells;
    if (auto * g = qobject_cast<QGridLayout *> (bandButtons))
      for (int i = 0; i < g->count (); ++i)
        if (auto * w = g->itemAt (i)->widget ())
          {
            int r, c, rs, cs;
            g->getItemPosition (i, &r, &c, &rs, &cs);
            cells << Cell {r, c, w};
          }
    std::stable_sort (cells.begin (), cells.end (), [] (Cell const& a, Cell const& b) {
        return a.row != b.row ? a.row < b.row : a.column < b.column;
      });
    for (auto const& cell : cells)
      {
        detach (bandButtons, cell.w);
        cell.w->setParent (bandHolder);
        cell.w->setSizePolicy (QSizePolicy::Preferred, QSizePolicy::Fixed);
        bandFlow->addWidget (cell.w);
      }
  }
  bandHolder->setSizePolicy (QSizePolicy::Expanding, QSizePolicy::Preferred);
  bandHolder->installEventFilter (this);
  m_bandHolder = bandHolder;
  DubxFlowLayout::track (bandHolder);
  m_bandSeparator = separator (m_header);
  headerLayout->addWidget (m_bandSeparator);
  headerLayout->addWidget (bandHolder, 1, Qt::AlignVCenter);
  if (menus) headerLayout->addWidget (menus, 0, Qt::AlignVCenter);
  headerLayout->addWidget (utc, 0, Qt::AlignVCenter);
  if (auto * clock = qobject_cast<QLabel *> (utc)) clock->setAlignment (Qt::AlignRight | Qt::AlignVCenter);
  // the readouts' designer margin (5 px all round) only made the header taller
  for (auto * w : {dialFreq, utc})
    if (auto * label = qobject_cast<QLabel *> (w)) label->setMargin (1);

  // ---- the modes, in the header after the band (as many rows as the width needs)
  {
    auto * old = modeButtons->layout ();
    QList<QWidget *> buttons;
    for (int i = 0; i < old->count (); ++i)
      if (auto * w = old->itemAt (i)->widget ()) buttons << w;
    for (auto * w : buttons) old->removeWidget (w);
    delete old;
    auto * modeFlow = new DubxFlowLayout {modeButtons, 4, 4};
    modeFlow->setUniform (true);
    int widest = 0;
    for (auto * w : buttons)
      {
        w->setSizePolicy (QSizePolicy::Preferred, QSizePolicy::Fixed);
        modeFlow->addWidget (w);
        w->ensurePolished ();
        widest = qMax (widest, w->sizeHint ().width ());
      }
    // never more than two rows of modes
    modeButtons->setMinimumWidth (4 * widest + 3 * modeFlow->horizontalSpacing ());
    modeButtons->setSizePolicy (QSizePolicy::Preferred, QSizePolicy::Fixed);
    DubxFlowLayout::track (modeButtons);
  }

  // ---- left rail: the input level and the Tx drive
  auto * railLayout = new QVBoxLayout;
  railLayout->setContentsMargins (8, 8, 8, 8);
  railLayout->setSpacing (6);
  m_rail = card ("dubxCard", railLayout, m_content);
  m_rail->setObjectName ("dubxRail");
  m_railCaption = caption (tr ("Levels"), m_rail);
  railLayout->addWidget (m_railCaption, 0, Qt::AlignHCenter);
  {
    // the meter column's spacer kept the meter off the slider: the two stand together
    std::function<void (QLayout *)> pack = [&] (QLayout * l) {
      for (int i = 0; l && i < l->count (); ++i)
        {
          auto * item = l->itemAt (i);
          if (auto * spacer = item->spacerItem ())
            spacer->changeSize (0, 0, QSizePolicy::Fixed, QSizePolicy::Minimum);
          pack (item->layout ());
        }
    };
    pack (meterColumn);
    // the meter's dB scale (a plain widget beside the bar): the slim rail does without it
    for (int i = 0; i < meterColumn->count (); ++i)
      if (auto * meter = meterColumn->itemAt (i)->widget ())
        for (auto * part : meter->findChildren<QWidget *> (QString {}, Qt::FindDirectChildrenOnly))
          if (!qobject_cast<QLabel *> (part) && QByteArray {part->metaObject ()->className ()} == "QWidget")
            m_meterScale = part;
  }
  auto * levels = new QHBoxLayout;
  levels->setContentsMargins (0, 0, 0, 0);
  levels->setSpacing (4);
  levels->addStretch (1);
  levels->addLayout (meterColumn);
  if (driveColumn) levels->addLayout (driveColumn);
  else
    {
      auto * column = new QVBoxLayout;
      column->addWidget (driveLabel, 0, Qt::AlignHCenter);
      column->addWidget (drive, 1);
      levels->addLayout (column);
    }
  levels->addStretch (1);
  railLayout->addLayout (levels, 1);
  m_rail->setSizePolicy (QSizePolicy::Fixed, QSizePolicy::Preferred);

  // ---- centre: waterfall and decodes in a splitter
  m_waterfallHost = new QWidget {m_content};
  m_waterfallHost->setObjectName ("dubxWaterfallHost");
  auto * hostLayout = new QVBoxLayout {m_waterfallHost};
  hostLayout->setContentsMargins (0, 0, 0, 0);

  auto * decodesLayout = new QVBoxLayout;
  decodesLayout->setContentsMargins (1, 1, 1, 4);
  decodesLayout->setSpacing (2);
  {
    // the two panes as tabs, when the card is too narrow for them side by side
    m_decodeTabs = new QTabBar {m_content};
    m_decodeTabs->setObjectName ("dubxDecodeTabs");
    m_decodeTabs->setDrawBase (false);
    m_decodeTabs->setExpanding (false);
    m_decodeTabs->setUsesScrollButtons (false);
    m_decodeTabs->setElideMode (Qt::ElideRight);
    m_decodeTabs->addTab (QString {});
    m_decodeTabs->addTab (QString {});
    m_decodeTabs->hide ();
    m_decodeTabs->installEventFilter (this);
    auto * tabsRow = new QHBoxLayout;
    tabsRow->setContentsMargins (6, 4, 6, 0);
    tabsRow->addWidget (m_decodeTabs, 1);
    decodesLayout->addLayout (tabsRow);
    connect (m_decodeTabs, &QTabBar::currentChanged, this, [this] (int index) {selectDecodeTab (index);});
    m_decodeTabsTimer = new QTimer {this};
    m_decodeTabsTimer->setInterval (1000);
    connect (m_decodeTabsTimer, &QTimer::timeout, this, [this] {
        // the titles follow the mode; a mode with one pane has no tabs
        if (m_decodeTabsOn) applyDecodeTabs (true);
      });
    if (auto * panes = qobject_cast<QSplitter *> (decodesSplitter))
      for (int i = 0; i < 2 && i < panes->count (); ++i)
        if (auto * edit = panes->widget (i)->findChild<QTextEdit *> ())
          connect (edit, &QTextEdit::textChanged, this, [this, i, edit] {
              if (!m_decodeTabsOn || m_decodeTabs->currentIndex () == i || m_decodeUnseen[i]
                  || edit->document ()->isEmpty ()) return;
              m_decodeUnseen[i] = true;   // new text in the pane that is not in view
              syncDecodeTabs ();
            });
  }
  decodesLayout->addWidget (decodesSplitter, 1);
  {
    // under the decoded messages: what is decoded and shown (early decode, CQ only, the
    // band-pass filter, DUB wide band), then the options the classic row had there
    auto * row = new QHBoxLayout;
    row->setContentsMargins (10, 2, 10, 2);
    row->setSpacing (10);
    auto * decoding = new QWidget {m_content};
    decoding->setObjectName ("dubxDecodingGroup");
    auto * line = new QHBoxLayout {decoding};
    line->setContentsMargins (0, 0, 0, 0);
    line->setSpacing (10);
    m_decodingCaption = caption (tr ("Decoding"), decoding);
    line->addWidget (m_decodingCaption, 0, Qt::AlignVCenter);
    for (auto * w : {early, cqOnly, bypass, wideSwitch})
      if (w)
        {
          w->setParent (decoding);
          w->setSizePolicy (QSizePolicy::Fixed, QSizePolicy::Fixed);
          line->addWidget (w, 0, Qt::AlignVCenter);
        }
    row->addWidget (decoding);
    row->addLayout (decodeOptions, 1);
    decodesLayout->addLayout (row);
  }
  m_decodesCard = card ("dubxCard", decodesLayout, m_content);
  for (auto * name : {"lh_decodes_headings_label", "rh_decodes_headings_label",
                      "lh_decodes_title_label", "rh_decodes_title_label"})
    if (auto * label = decodesSplitter->findChild<QLabel *> (name))
      {
        // the column headings run under the pane's own width (as the text does), and do not
        // hold the panes wider than the window can give
        label->setMinimumWidth (1);
        label->setSizePolicy (QSizePolicy::Ignored, label->sizePolicy ().verticalPolicy ());
        if (QString {name}.endsWith ("title_label")) m_decodeTitles << label;
        else if (auto * text = label->parentWidget () ? label->parentWidget ()->findChild<QTextEdit *> () : nullptr)
          {
            // the head of a table: in a pane narrower than its columns (Echo, WSPR and
            // FreqCal have long lines) the text scrolls sideways and the headings go with it
            m_headings.append (Heading {label, text});
            label->setProperty ("dubxTableHead", true);
            label->installEventFilter (this);
            text->viewport ()->installEventFilter (this);
            auto * bar = text->horizontalScrollBar ();
            connect (bar, &QScrollBar::valueChanged, label, [label] {label->update ();});
            connect (bar, &QScrollBar::rangeChanged, label, [label] {label->update ();});
          }
      }
  m_decodesCard->setMinimumHeight (120);

  m_centreSplitter = new QSplitter {Qt::Vertical, m_content};
  m_centreSplitter->setObjectName ("dubxCentreSplitter");
  m_centreSplitter->setChildrenCollapsible (false);
  m_centreSplitter->setHandleWidth (8);
  m_centreSplitter->addWidget (m_waterfallHost);
  m_centreSplitter->addWidget (m_decodesCard);

  // the action bar: receive and transmit; the groups wrap when the bar is narrow
  m_actionBar = new QWidget {central};
  m_actionBar->setObjectName ("dubxActionBar");
  auto * actionFlow = new DubxFlowLayout {m_actionBar, 14, 4};
  actionFlow->setContentsMargins (8, 4, 8, 6);
  actionFlow->setFill (true);
  auto group = [&] (QString const& title, char const * name, QList<QWidget *> const& members) {
    auto * box = new QWidget {m_actionBar};
    box->setObjectName (name);
    auto * column = new QVBoxLayout {box};
    column->setContentsMargins (0, 0, 0, 0);
    column->setSpacing (2);
    auto * heading = caption (title, box);
    m_actionCaptions << heading;
    column->addWidget (heading);
    auto * row = new QHBoxLayout;
    row->setContentsMargins (0, 0, 0, 0);
    row->setSpacing (4);
    for (auto * w : members)
      {
        if (!w) continue;
        w->setParent (box);
        if (qobject_cast<QAbstractButton *> (w) && !qobject_cast<QCheckBox *> (w))
          w->setSizePolicy (QSizePolicy::Preferred, QSizePolicy::Fixed);
        else if (qobject_cast<QCheckBox *> (w))
          {
            // the room a wider row gives goes to the buttons, not into gaps between the boxes
            w->setSizePolicy (QSizePolicy::Fixed, QSizePolicy::Fixed);
            row->addSpacing (4);
          }
        row->addWidget (w, 0, Qt::AlignVCenter);
      }
    column->addLayout (row);
    actionFlow->addWidget (box);
    return box;
  };
  auto const a = [&] (char const * name) {return action.value (name);};
  group (tr ("Receive"), "dubxReceiveGroup",
         {a ("monitorButton"), a ("stopButton"), a ("DecodeButton"), a ("EraseButton"),
          a ("ClrAvgButton"), a ("sbEchoAvg")});
  group (tr ("Transmit"), "dubxTransmitGroup",
         {a ("autoButton"), a ("stopTxButton"), a ("tuneButton"), autoCq, autoCall});
  if (autoBoxes && autoBoxes != m_window) autoBoxes->hide ();   // emptied: its boxes are in the groups
  // anything else the row held (a later addition) keeps a place
  {
    QList<QWidget *> rest;
    for (auto * w : actionWidgets)
      if (w != logQso && w != menus && w != autoBoxes && w->parentWidget () != nullptr
          && !w->parentWidget ()->objectName ().startsWith ("dubx")) rest << w;
    if (!rest.isEmpty ()) group (QString {}, "dubxMoreGroup", rest);
  }
  // the way to the controls a small window has no room for (see the top of the file)
  m_more = new QPushButton {tr ("More"), m_actionBar};
  m_more->setObjectName ("dubxMoreButton");
  m_more->setToolTip (tr ("The controls that do not fit in a window of this size"));
  m_more->setAccessibleName (tr ("More controls"));
  m_moreGroup = group (QString {}, "dubxOverflowGroup", {m_more});
  m_moreGroup->hide ();
  connect (m_more, &QPushButton::clicked, this, [this] {showOverflow ();});
  // the menus a narrow window has no room for are behind the menu bar's own button: give it a
  // face (the style sheet leaves it without its arrow)
  if (auto * bar = m_window->menuBar ())
    if (auto * rest = bar->findChild<QToolButton *> ("qt_menubar_ext_button"))
      {
        rest->setIcon (QIcon {});
        rest->setText (QString {QChar {0x00BB}});
        rest->setToolButtonStyle (Qt::ToolButtonTextOnly);
        rest->setToolTip (tr ("More menus"));
      }
  // the Next radio buttons: a target as high as the row's other controls
  for (auto * radio : stack->findChildren<QRadioButton *> ()) radio->setMinimumHeight (24);
  m_actionBar->setSizePolicy (QSizePolicy::Preferred, QSizePolicy::Fixed);
  DubxFlowLayout::track (m_actionBar);

  auto * centreLayout = new QVBoxLayout;
  centreLayout->setContentsMargins (0, 0, 0, 0);
  centreLayout->setSpacing (8);
  centreLayout->addWidget (m_centreSplitter, 1);

  // ---- right: the QSO panel: the DX station, the messages to it, then the frequencies and
  // the report (set once a QSO; the messages are in view first also on a low screen)
  if (qsoRow) qsoRow->setDirection (QBoxLayout::BottomToTop);
  // the designer's vertical spacers between the QSO controls and the messages only open gaps
  if (auto * page = qsoRow ? qsoRow->parentWidget () : nullptr)
    {
      std::function<void (QLayout *)> closeGaps = [&] (QLayout * l) {
        for (int i = 0; l && i < l->count (); ++i)
          {
            auto * item = l->itemAt (i);
            if (auto * spacer = item->spacerItem ())
              {
                if (spacer->expandingDirections () & Qt::Vertical)
                  spacer->changeSize (0, 0, QSizePolicy::Minimum, QSizePolicy::Fixed);
              }
            closeGaps (item->layout ());
          }
        if (l) l->invalidate ();
      };
      closeGaps (page->layout ());
    }
  if (auto * tabs = stack->findChild<QTabWidget *> ("tabWidget"))
    {
      // the pages by name along the top instead of 1, 2, 3 down the side
      tabs->setTabPosition (QTabWidget::North);
      tabs->setTabText (0, tr ("Messages"));
      tabs->setTabText (1, tr ("Fox"));
      tabs->setTabText (2, tr ("Hopping"));
      tabs->setDocumentMode (false);
      for (int i = 0; i < tabs->count (); ++i)
        if (auto * g = qobject_cast<QGridLayout *> (tabs->widget (i)->layout ()))
          {
            // the rows from the top of the page; the room left over goes under them
            for (int r = 0; r < g->rowCount (); ++r) g->setRowStretch (r, 0);
            g->setRowStretch (g->rowCount (), 1);
          }
    }
  // a stack of pages is as big as its biggest page, also when that page is not in view (the
  // JTTY page in the other modes, the band hopping page of the messages): only the page in
  // view counts
  auto fitPages = [this] (auto * pages) {
    auto fit = [pages] {
      for (int i = 0; i < pages->count (); ++i)
        {
          auto * page = pages->widget (i);
          auto const policy = i == pages->currentIndex () ? QSizePolicy::Preferred : QSizePolicy::Ignored;
          page->setSizePolicy (policy, policy);
        }
      pages->updateGeometry ();
    };
    fit ();
    connect (pages, &std::remove_pointer_t<decltype (pages)>::currentChanged, this, fit);
  };
  if (auto * qso = stack->findChild<QWidget *> ("QSO_controls_widget"))
    {
      // its size hint carries the widest message page: it may be narrower than that
      qso->setSizePolicy (QSizePolicy::Preferred, qso->sizePolicy ().verticalPolicy ());
    }
  if (auto * beacon = stack->findChild<QWidget *> ("WSPR_controls_widget"))
    {
      // the page of the beacon modes (WSPR, FST4W): its controls from the top left of the
      // panel, as on the QSO page (the designer's spacers held them in the middle, under a
      // gap); what is left over stays under them
      if (auto * g = qobject_cast<QGridLayout *> (beacon->layout ()))
        {
          for (int i = 0; i < g->count (); ++i)
            if (auto * spacer = g->itemAt (i)->spacerItem ())
              {
                int row, column, rows, columns;
                g->getItemPosition (i, &row, &column, &rows, &columns);
                if (row == 0 || column == 0) spacer->changeSize (0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
              }
          g->setContentsMargins (0, 0, 0, 0);
          g->setSpacing (0);
          g->invalidate ();
        }
      for (auto * pages = qobject_cast<QStackedWidget *> (stack); pages && !m_beaconPage; )
        {
          for (int i = 0; i < pages->count (); ++i)
            if (pages->widget (i)->isAncestorOf (beacon)) m_beaconPage = pages->widget (i);
          break;
        }
      m_beaconRow = beacon->findChild<QBoxLayout *> ("horizontalLayout_12");
      if (m_beaconRow)
        {
          // (the columns keep their own widths: the first is not stretched over the second)
          for (int i = 0; i < m_beaconRow->count (); ++i)
            if (auto * column = m_beaconRow->itemAt (i)->layout ()) column->setAlignment (Qt::AlignTop);
        }
    }
  stack->setSizePolicy (QSizePolicy::Preferred, QSizePolicy::Preferred);   // was Fixed: its hint
  if (auto * tabs = stack->findChild<QTabWidget *> ("tabWidget"))
    tabs->setSizePolicy (QSizePolicy::Expanding, QSizePolicy::Preferred);
  if (auto * pages = qobject_cast<QStackedWidget *> (stack)) fitPages (pages);
  if (auto * tabs = stack->findChild<QTabWidget *> ("tabWidget")) fitPages (tabs);
  if (logQso)
    {
      if (auto * row = qobject_cast<QBoxLayout *> (lookupRow))
        {
          logQso->setParent (dxControls);
          logQso->setSizePolicy (QSizePolicy::Ignored, QSizePolicy::Fixed);
          logQso->setMinimumWidth (logQso->sizeHint ().width ());
          row->addWidget (logQso, 1);
        }
      else
        {
          actionFlow->addWidget (logQso);
        }
    }
  // (a grid: in the two-column arrangement the messages stand beside the rest, in column 1)
  auto * rightLayout = new QGridLayout;
  rightLayout->setContentsMargins (10, 8, 10, 8);
  rightLayout->setHorizontalSpacing (10);
  rightLayout->setVerticalSpacing (6);
  auto * qsoTitle = new QLabel {tr ("QSO"), m_content};
  qsoTitle->setProperty ("dubxRole", "cardTitle");
  rightLayout->addWidget (qsoTitle, 0, 0);
  m_rightGrid = rightLayout;
  m_qsoTitle = qsoTitle;
  m_qsoTabs = stack->findChild<QTabWidget *> ("tabWidget");
  dxControls->installEventFilter (this);    // shown and hidden by the mode: see eventFilter
  if (auto * az = dxControls->findChild<QLabel *> ("labAz"))
    {
      // the azimuth and distance line takes room only when there is something to show
      m_azimuth = az;
      syncAzimuth ();
    }
  // the station and the page with the frequencies stay together: one page of a paged panel
  m_qsoStation = new QWidget {m_content};
  m_qsoStation->setObjectName ("dubxQsoStation");
  auto * stationLayout = new QVBoxLayout {m_qsoStation};
  stationLayout->setContentsMargins (0, 0, 0, 0);
  stationLayout->setSpacing (6);
  m_qsoDxWrap = new QWidget {m_content};
  m_qsoDxWrap->setObjectName ("dubxQsoDx");
  auto * dxWrapLayout = new QVBoxLayout {m_qsoDxWrap};
  dxWrapLayout->setContentsMargins (0, 0, 0, 0);
  dxWrapLayout->addWidget (dxControls);
  stationLayout->addWidget (m_qsoDxWrap);
  stationLayout->addWidget (stack);
  rightLayout->addWidget (m_qsoStation, 1, 0);
  // the pager of the paged panel, in the title's place
  m_qsoPager = new QTabBar {m_content};
  m_qsoPager->setObjectName ("dubxQsoPager");
  m_qsoPager->setDrawBase (false);
  m_qsoPager->setExpanding (false);
  m_qsoPager->setUsesScrollButtons (false);
  m_qsoPager->addTab (tr ("QSO"));
  m_qsoPager->addTab (tr ("Transmit"));
  m_qsoPager->hide ();
  rightLayout->addWidget (m_qsoPager, 0, 0, Qt::AlignLeft);
  connect (m_qsoPager, &QTabBar::currentChanged, this, [this] {applyQsoPage ();});
  rightLayout->setRowStretch (3, 1);        // what the panel does not need stays under it
  m_right = card ("dubxCard", rightLayout, m_content);
  m_right->setObjectName ("dubxQsoPanel");
  m_right->setSizePolicy (QSizePolicy::Preferred, QSizePolicy::Expanding);

  auto * body = new QHBoxLayout;
  body->setContentsMargins (8, 0, 8, 0);
  body->setSpacing (8);
  body->addWidget (m_rail);
  body->addLayout (centreLayout, 1);
  // the QSO panel is the tallest part (DUB, Fox/Hound pages): on a low screen it scrolls
  // on its own, so that the waterfall and the decodes keep the height of the window
  auto * rightScroll = new QScrollArea {m_content};
  rightScroll->setObjectName ("dubxQsoScroll");
  rightScroll->setFrameShape (QFrame::NoFrame);
  rightScroll->setHorizontalScrollBarPolicy (Qt::ScrollBarAlwaysOff);
  rightScroll->setVerticalScrollBarPolicy (Qt::ScrollBarAsNeeded);
  rightScroll->setWidgetResizable (true);
  rightScroll->viewport ()->setAutoFillBackground (false);
  rightScroll->setStyleSheet ("QScrollArea#dubxQsoScroll, QScrollArea#dubxQsoScroll > QWidget#qt_scrollarea_viewport {background: transparent;}");
  rightScroll->setWidget (m_right);
  m_right->installEventFilter (this);
  rightScroll->setSizePolicy (QSizePolicy::Preferred, QSizePolicy::Expanding);
  rightScroll->setMinimumHeight (120);
  m_rightScroll = rightScroll;
  syncRightWidth ();
  body->addWidget (rightScroll);

  contentLayout->addWidget (m_header);
  contentLayout->addLayout (body, 1);

  auto * scroll = new QScrollArea {central};
  scroll->setObjectName ("dubxContentScroll");
  scroll->setFrameShape (QFrame::NoFrame);
  scroll->setWidgetResizable (true);
  scroll->setHorizontalScrollBarPolicy (Qt::ScrollBarAsNeeded);
  scroll->setVerticalScrollBarPolicy (Qt::ScrollBarAsNeeded);
  scroll->viewport ()->setAutoFillBackground (false);
  scroll->setStyleSheet ("QScrollArea#dubxContentScroll, QScrollArea#dubxContentScroll > QWidget#qt_scrollarea_viewport {background: transparent;}");
  scroll->setWidget (m_content);
  m_contentScroll = scroll;

  centralLayout->setContentsMargins (0, 0, 0, 8);
  centralLayout->setSpacing (0);
  centralLayout->insertWidget (0, scroll, 1);
  // the action bar stays under the scroll area: Halt Tx, Tune and Monitor are in view also when
  // the layout above them has to scroll (a large display scale on a small screen); receive at
  // the left, transmit at the right next to the messages
  m_actionHolder = new QWidget {central};
  m_actionHolder->setObjectName ("dubxActionHolder");
  auto * holderLayout = new QVBoxLayout {m_actionHolder};
  holderLayout->setContentsMargins (8, 8, 8, 0);
  holderLayout->addWidget (m_actionBar);
  centralLayout->insertWidget (1, m_actionHolder);
  // the emptied classic panel stays: its show/hide is how the SWL view speaks
  m_lowerPanel->setMaximumHeight (0);
  m_lowerPanel->installEventFilter (this);

  // the styled cards keep their names apart for the style sheet, but share a look
  for (auto * w : {m_rail, m_decodesCard, m_right, m_actionBar})
    {
      w->setProperty ("dubxCard", true);
      w->setAttribute (Qt::WA_StyledBackground);
    }

  // ---- the buttons that matter most get their roles
  applyRoles ();
  for (auto * w : p.monitor + p.transmit + p.decode)
    {
      w->setProperty ("dubxLamp", true);
    }

  if (m_wideGraph)
    {
      m_wideGraph->groupControls ();
      m_wideGraph->installEventFilter (this);
      if (auto * box = m_wideGraph->findChild<QCheckBox *> ("cbControls"))
        {
          // a new profile: the plot and the decodes are what the window is for, the waterfall's
          // settings (set once a session) wait behind their named box under the plot
          if (!m_settings->contains ("WideGraph/HideControls"))
            {
              m_wfControlsFolded = false;
              box->setChecked (false);
            }
          m_wfControls = m_wideGraph->findChild<QWidget *> ("controls_widget");
          connect (box, &QCheckBox::toggled, this, [this] (bool on) {
              // opened by the operator: they are his again, the layout does not bring them back
              if (on && !m_adapting) m_wfControlsFolded = false;
              // a centre too narrow for them (they would take the plot's height): over the window
              if (on && !m_adapting && !wfControlsInline ()) showWfPanel ();
              else if (!on && m_wfPanel && m_wfPanel->isVisible ()) m_wfPanel->hide ();
              else if (auto * bar = m_wideGraph ? m_wideGraph->findChild<QWidget *> ("wfControlsBar") : nullptr)
                bar->setVisible (on || !m_wideGraph->embedded () || m_heightClass > Low);
              if (m_wfControlsProxy && m_wfControlsProxy->isChecked () != on)
                {
                  QSignalBlocker blocker {m_wfControlsProxy};
                  m_wfControlsProxy->setChecked (on);
                }
              // the controls come on top of the plot's share, they do not squeeze the plot
              QTimer::singleShot (0, this, [this] {applyDefaultSplit ();});
            });
        }
    }

  // ---- the More panel and what can move into it
  m_morePanel = new QFrame {m_window, Qt::Popup};
  m_morePanel->setObjectName ("dubxMorePanel");
  auto * panelLayout = new QVBoxLayout {m_morePanel};
  panelLayout->setContentsMargins (12, 10, 12, 12);
  panelLayout->setSpacing (10);
  auto section = [&] (QString const& title, char const * name) {
    auto * box = new QWidget {m_morePanel};
    box->setObjectName (name);
    auto * column = new QVBoxLayout {box};
    column->setContentsMargins (0, 0, 0, 0);
    column->setSpacing (6);
    column->addWidget (caption (title, box));
    panelLayout->addWidget (box);
    m_moreSections << box;
    return box;
  };
  auto * decodingSection = section (tr ("Decoding"), "dubxMoreDecoding");
  auto * receiveSection = section (tr ("Receive"), "dubxMoreReceive");
  auto * transmitSection = section (tr ("Transmit"), "dubxMoreTransmit");
  auto * viewSection = section (tr ("View"), "dubxMoreView");
  for (auto * w : {early, cqOnly, bypass}) addFold (w, decodingSection, FoldCentre);
  for (auto * w : {a ("EraseButton"), a ("ClrAvgButton"), a ("sbEchoAvg")}) addFold (w, receiveSection, FoldCompact);
  for (auto * w : {autoCq, autoCall}) addFold (w, transmitSection, FoldNarrow);
  addFold (menus, viewSection, FoldCompact);
  m_viewSection = viewSection;
  if (auto * box = m_wideGraph ? m_wideGraph->findChild<QCheckBox *> ("cbControls") : nullptr)
    {
      // the waterfall's controls, folded in a short window, by name (their own check box is a
      // small unlabelled one on the frequency ruler)
      m_wfControlsProxy = new QCheckBox {tr ("Waterfall controls"), viewSection};
      m_wfControlsProxy->setObjectName ("dubxWaterfallControlsCheck");
      m_wfControlsProxy->setToolTip (tr ("Show the waterfall's settings under the plot"));
      m_wfControlsProxy->setChecked (box->isChecked ());
      viewSection->layout ()->addWidget (m_wfControlsProxy);
      connect (m_wfControlsProxy, &QCheckBox::toggled, box, &QCheckBox::setChecked);
    }

  m_adaptTimer = new QTimer {this};
  m_adaptTimer->setSingleShot (true);
  m_adaptTimer->setInterval (60);
  connect (m_adaptTimer, &QTimer::timeout, this, [this] {adapt ();});
  m_window->installEventFilter (this);
  m_decodesCard->installEventFilter (this);
  if (auto * bar = m_window->statusBar ())
    {
      // a temporary message never takes the badges away: see DubxStatusNote.hpp
      auto * note = new DubxStatusNote {bar};
      note->setAnimated (DubxTheme::animations ());
    }
  if (auto * pages = qobject_cast<QStackedWidget *> (stack))
    connect (pages, &QStackedWidget::currentChanged, this, [this] {
        // the two-column QSO panel is that of the QSO page only
        if (m_widthClass >= 0) QTimer::singleShot (0, this, [this] {applyLayout (false);});
      });
  m_built = true;

  m_settings->beginGroup (settingsGroup);
  auto const sizes = m_settings->value (splitterKey).toByteArray ();
  m_settings->endGroup ();
  placeWaterfall ();
  // a split the operator has chosen is his; until then it follows the window (applyDefaultSplit)
  m_splitterUser = !sizes.isEmpty () && m_centreSplitter->restoreState (sizes);
  if (!m_splitterUser) m_centreSplitter->setSizes ({420, 580});
  connect (m_centreSplitter, &QSplitter::splitterMoved, this, [this] {m_splitterUser = true;});
  syncLowerPanelVisibility ();
}

// The waterfall's controls open in the window when the rows they need at the waterfall's
// width leave the plot and the decodes their room (a third of the centre at most); in a
// narrower centre they would stand five rows high on the plot's place.
bool DubxShell::wfControlsInline () const
{
  if (!m_built || !m_wideGraph || !m_wideGraph->embedded () || !m_wfControls || m_wideGraph->width () < 100)
    return true;
  auto * flow = dynamic_cast<DubxFlowLayout *> (m_wfControls->layout ());
  if (!flow) return true;
  return flow->heightForWidth (m_wideGraph->width ()) * 3 <= m_centreSplitter->height ();
}

// ... there they open in a panel over the window, under their box, as wide as the window
// allows; the panel closes like a menu and the controls go home, folded.
void DubxShell::showWfPanel ()
{
  auto * box = m_wideGraph ? m_wideGraph->findChild<QCheckBox *> ("cbControls") : nullptr;
  auto * home = m_wideGraph ? m_wideGraph->layout () : nullptr;
  auto * flow = m_wfControls ? dynamic_cast<DubxFlowLayout *> (m_wfControls->layout ()) : nullptr;
  if (!box || !home || !flow) return;
  if (m_morePanel) m_morePanel->hide ();
  if (!m_wfPanel)
    {
      m_wfPanel = new QFrame {m_window, Qt::Popup};
      m_wfPanel->setObjectName ("dubxWaterfallPanel");
      m_wfPanel->setAttribute (Qt::WA_NoMouseReplay);   // a click on the box closes it, no more
      auto * panelLayout = new QVBoxLayout {m_wfPanel};
      panelLayout->setContentsMargins (12, 10, 12, 12);
      m_wfPanel->installEventFilter (this);
    }
  auto const& c = DubxTheme::colors ();
  m_wfPanel->setStyleSheet (QString {"QFrame#dubxWaterfallPanel {background-color: %1; border: 1px solid %2;}"}
                            .arg (c.panel.name (), c.border.name ()));
  // (the rows at the panel's width: the controls still have the minimum height of the centre's)
  int const width = qMax (320, qMin (m_window->width () - 32, 1040));
  int const rows = flow->heightForWidth (width - 26);
  int const height = rows + 24;
  home->removeWidget (m_wfControls);
  m_wfControls->setParent (m_wfPanel);
  m_wfControls->setMinimumHeight (rows);
  m_wfControls->resize (width - 26, rows);
  m_wfPanel->layout ()->addWidget (m_wfControls);
  m_wfControls->show ();
  m_wfPanel->setFixedSize (width, height);
  auto const corner = m_window->mapToGlobal (QPoint {0, 0});
  auto at = box->isVisible () ? box->mapToGlobal (QPoint {0, box->height () + 4})
    : m_wideGraph->mapToGlobal (QPoint {8, m_wideGraph->height () + 4});
  at.setX (qMax (corner.x () + 16, qMin (at.x () - 8, corner.x () + m_window->width () - 16 - width)));
  if (auto * screen = m_window->screen ())
    {
      auto const area = screen->availableGeometry ();
      at.setX (qMax (area.left (), qMin (at.x (), area.right () + 1 - width)));
      at.setY (qMax (area.top (), qMin (at.y (), area.bottom () + 1 - height)));
    }
  m_wfPanel->move (at);
  m_wfPanel->show ();
}

void DubxShell::closeWfPanel ()
{
  if (!m_wfPanel || !m_wfControls || m_wfControls->parentWidget () != m_wfPanel) return;
  m_wfPanel->layout ()->removeWidget (m_wfControls);
  if (m_wideGraph && m_wideGraph->layout ())
    {
      m_wfControls->setParent (m_wideGraph);
      m_wideGraph->layout ()->addWidget (m_wfControls);      // the last one there, as before
      m_wfControls->hide ();
      if (auto * box = m_wideGraph->findChild<QCheckBox *> ("cbControls"))
        {
          bool const was = m_adapting;
          m_adapting = true;                                  // (the layout's own doing)
          box->setChecked (false);
          m_adapting = was;
        }
    }
}

void DubxShell::applyDefaultSplit ()
{
  if (!m_built || m_splitterUser || !m_wideGraph || !m_wideGraph->embedded ()
      || !m_waterfallHost || m_waterfallHost->isHidden () || m_centreSplitter->count () < 2)
    return;
  int const total = m_centreSplitter->height () - m_centreSplitter->handleWidth ();
  if (total < 240) return;
  // the plot's share grows with the room: 42 % of a low centre (the decodes keep their ten
  // lines), half of one from 560 px (there the history on the waterfall is worth more than a
  // thirtieth line of decodes).  Open controls come on top of the share, as long as the
  // decodes keep a third of the height.
  double const share = qBound (.42, .42 + (total - 360) * .08 / 200., .50);
  int extra = 0;
  if (auto * controls = m_wideGraph->findChild<QWidget *> ("controls_widget"))
    if (controls->isVisibleTo (m_wideGraph)) extra = controls->height ();
  int const plot = qMin (qRound (total * share) + extra, total * 2 / 3);
  QList<int> const sizes = m_centreSplitter->indexOf (m_waterfallHost) == 0
    ? QList<int> {plot, total - plot} : QList<int> {total - plot, plot};
  if (sizes != m_centreSplitter->sizes ()) m_centreSplitter->setSizes (sizes);
}

QWidget * DubxShell::separator (QWidget * parent)
{
  auto * line = new QFrame {parent};
  line->setObjectName ("dubxSeparator");
  line->setFrameShape (QFrame::NoFrame);
  line->setFixedWidth (1);
  line->setSizePolicy (QSizePolicy::Fixed, QSizePolicy::Expanding);
  line->setAttribute (Qt::WA_StyledBackground);
  return line;
}

QLabel * DubxShell::caption (QString const& text, QWidget * parent)
{
  auto * label = new QLabel {text, parent};
  label->setProperty ("dubxRole", "caption");
  label->setObjectName ("dubxCaption");
  return label;
}

void DubxShell::placeWaterfall ()
{
  if (!m_built || !m_wideGraph) return;
  auto * hostLayout = m_waterfallHost->layout ();
  bool const wasVisible = m_wideGraph->isVisible ();
  if (m_waterfall == Waterfall::Window)
    {
      if (m_wideGraph->embedded ())
        {
          hostLayout->removeWidget (m_wideGraph);
          m_wideGraph->setEmbedded (false);
          if (wasVisible) m_wideGraph->showNormal ();
        }
      m_waterfallHost->hide ();
    }
  else
    {
      if (!m_wideGraph->embedded ())
        {
          bool const show = wasVisible || !m_window->isVisible ();
          m_wideGraph->setEmbedded (true);
          m_wideGraph->setParent (m_waterfallHost);
          hostLayout->addWidget (m_wideGraph);
          if (show) m_wideGraph->show ();
        }
      m_centreSplitter->insertWidget (m_waterfall == Waterfall::Top ? 0 : 1, m_waterfallHost);
      m_waterfallHost->setVisible (m_wideGraph->isVisibleTo (m_waterfallHost) && m_lowerPanel->isVisibleTo (m_window));
    }
  applyWaterfallControls ();
  if (m_widthClass >= 0) applyFolds ();
  syncMenu ();
}

void DubxShell::setWaterfall (Waterfall w)
{
  if (w == m_waterfall && (m_built || w == Waterfall::Window)) {syncMenu (); return;}
  // keep the waterfall's height when it moves between top and bottom
  QList<int> sizes;
  if (m_built) sizes = m_centreSplitter->sizes ();
  bool const flip = m_built && sizes.size () == 2
    && ((m_waterfall == Waterfall::Top && w == Waterfall::Bottom)
        || (m_waterfall == Waterfall::Bottom && w == Waterfall::Top));
  m_waterfall = w;
  m_settings->beginGroup (settingsGroup);
  m_settings->setValue (DubxTheme::waterfallKey (), toString (w));
  m_settings->endGroup ();
  placeWaterfall ();
  if (flip) m_centreSplitter->setSizes ({sizes[1], sizes[0]});
  else QTimer::singleShot (0, this, [this] {applyDefaultSplit ();});
}

void DubxShell::showWaterfall ()
{
  if (!m_wideGraph) return;
  if (m_built && m_wideGraph->embedded ())
    {
      m_wideGraph->show ();
      m_waterfallHost->show ();
      return;
    }
  m_wideGraph->showNormal ();
  m_wideGraph->raise ();
}

void DubxShell::syncAzimuth ()
{
  if (!m_azimuth) return;
  // (not hidden: a hidden label does not tell its parent when its text changes)
  int const h = m_azimuth->text ().trimmed ().isEmpty () ? 0 : QWIDGETSIZE_MAX;
  if (m_azimuth->maximumHeight () != h) m_azimuth->setMaximumHeight (h);
}

void DubxShell::syncRightWidth ()
{
  if (!m_right || !m_rightScroll) return;
  // the scroll area hides no part of the panel sideways: it is as wide as the panel's least width
  auto * scroll = static_cast<QScrollArea *> (m_rightScroll);
  int const bar = scroll->verticalScrollBar ()->sizeHint ().width ();
  // the panel takes the width its contents need, and the decodes and the waterfall the rest
  int const least = m_right->minimumSizeHint ().width ();
  if (scroll->minimumWidth () != least + bar) scroll->setMinimumWidth (least + bar);
  if (scroll->maximumWidth () != least + bar) scroll->setMaximumWidth (least + bar);
}

bool DubxShell::eventFilter (QObject * o, QEvent * e)
{
  if (!m_headings.isEmpty () && (e->type () == QEvent::Paint || e->type () == QEvent::Resize))
    for (auto const& h : m_headings)
      {
        if (!h.label || !h.text || (o != h.label && o != h.text->viewport ())) continue;
        if (e->type () == QEvent::Resize || h.label->property ("dubxHeadText").toString () != h.label->text ())
          {
            // another width or another mode's headings: the text's width follows (once, later)
            h.label->setProperty ("dubxHeadText", h.label->text ());
            if (!m_headingsQueued)
              {
                m_headingsQueued = true;
                QMetaObject::invokeMethod (this, [this] {syncHeadings ();}, Qt::QueuedConnection);
              }
          }
        int const moved = h.text->horizontalScrollBar ()->value ();
        if (o == h.label && e->type () == QEvent::Paint && moved > 0)
          {
            // as QLabel draws its text, moved with the text under it
            auto * label = h.label.data ();
            QPainter p {label};
            auto room = label->contentsRect ();
            int const margin = label->margin ();
            room.adjust (margin, margin, -margin, -margin);
            int indent = label->indent ();
            if (indent < 0 && label->frameWidth ())
              indent = label->fontMetrics ().horizontalAdvance (QLatin1Char {'x'}) / 2 - margin;
            if (indent > 0) room.setLeft (room.left () + indent);
            p.setClipRect (label->contentsRect ());
            p.setFont (label->font ());
            QStyleOption option;
            option.initFrom (label);
            label->style ()->drawItemText (&p, QRect {room.left () - moved, room.top (), room.width () + moved + 4096, room.height ()},
                                           int (label->alignment ()) | Qt::TextSingleLine, option.palette,
                                           label->isEnabled (), label->text (), label->foregroundRole ());
            return true;
          }
        break;
      }
  if (o == m_decodeTabs && e->type () == QEvent::Resize && m_decodeTabsOn)
    {
      // whole titles or short names, by the room the bar has now
      QMetaObject::invokeMethod (this, [this] {if (m_decodeTabsOn) syncDecodeTabs ();}, Qt::QueuedConnection);
    }
  if (o == m_bandHolder && e->type () == QEvent::LayoutRequest && m_bandSeparator)
    {
      // the line before the band buttons only when there are band buttons (View > Band buttons)
      bool any = false;
      for (auto * b : m_bandHolder->findChildren<QWidget *> (QString {}, Qt::FindDirectChildrenOnly))
        any = any || !b->isHidden ();
      m_bandSeparator->setVisible (any);
    }
  if (m_azimuth && o == m_azimuth->parentWidget () && e->type () == QEvent::LayoutRequest)
    {
      syncAzimuth ();
    }
  if (o == m_parts.dxControls && m_built && m_widthClass >= 0
      && (e->type () == QEvent::ShowToParent || e->type () == QEvent::HideToParent))
    {
      // the mode shows or hides the station: the panel's arrangement and width follow
      QTimer::singleShot (0, this, [this] {applyLayout (false);});
    }
  if (o == m_window && m_built && (e->type () == QEvent::Resize || e->type () == QEvent::Show))
    {
      if (m_widthClass < 0) adapt (true);           // the first layout: before the first paint
      else if (!m_adaptTimer->isActive ()) m_adaptTimer->start ();
      if (e->type () == QEvent::Show)
        {
          QTimer::singleShot (0, this, [this] {applyDefaultSplit ();});
          static bool audit = false;
          if (!audit)
            {
              audit = true;
              DubxLayoutAudit::runFromEnvironment (m_window, [this] {return layoutState ();});
            }
        }
    }
  if (o == m_wfPanel && e->type () == QEvent::Hide)
    {
      QTimer::singleShot (0, this, [this] {closeWfPanel ();});
    }
  if (o == m_decodesCard && e->type () == QEvent::Resize)
    {
      QTimer::singleShot (0, this, [this] {
          checkQsoFit ();
          checkCentre ();
          // (the waterfall has the centre's width: open controls that no longer fit fold)
          if (!m_wfPanel || !m_wfPanel->isVisible ()) applyWaterfallControls ();
        });
    }
  if (o == m_right && e->type () == QEvent::LayoutRequest)
    {
      QTimer::singleShot (0, this, [this] {
          checkQsoFit ();
          syncRightWidth ();
        });
      return QObject::eventFilter (o, e);
    }
  if (o == m_lowerPanel && (e->type () == QEvent::ShowToParent || e->type () == QEvent::HideToParent))
    {
      QTimer::singleShot (0, this, [this] {syncLowerPanelVisibility ();});
    }
  else if (o == m_wideGraph && m_built && m_wideGraph->embedded ()
           && (e->type () == QEvent::ShowToParent || e->type () == QEvent::HideToParent))
    {
      // a mode without the waterfall (MSK144, fast JT9) hides it: give the room to the decodes
      bool const show = e->type () == QEvent::ShowToParent;
      QTimer::singleShot (0, this, [this, show] {
          if (m_waterfallHost) m_waterfallHost->setVisible (show && m_lowerPanel->isVisibleTo (m_window));
        });
    }
  return QObject::eventFilter (o, e);
}

void DubxShell::syncLowerPanelVisibility ()
{
  if (!m_built) return;
  // SWL view: the receive side only
  bool const controls = m_lowerPanel->isVisibleTo (m_window);
  for (auto * w : {m_rail, m_rightScroll, m_actionHolder})
    {
      w->setVisible (controls);
    }
  if (!controls && m_rxDocked)
    {
      // the second decode pane does not go away with the QSO panel it was docked in
      applyRxDock (false);
      QTimer::singleShot (0, this, [this] {checkCentre ();});
    }
  if (m_wideGraph && m_wideGraph->embedded ())
    m_waterfallHost->setVisible (m_wideGraph->isVisibleTo (m_waterfallHost));
}

void DubxShell::populateViewMenu (QMenu * menu)
{
  auto * section = menu->addSection (tr ("Appearance"));
  Q_UNUSED (section);

  m_waterfallGroup = new QActionGroup {this};
  m_waterfallGroup->setExclusive (true);
  m_waterfallTop = menu->addAction (tr ("Waterfall above the decodes"));
  m_waterfallBottom = menu->addAction (tr ("Waterfall below the decodes"));
  m_waterfallWindow = menu->addAction (tr ("Waterfall in a separate window"));
  m_waterfallTop->setObjectName ("actionDubxWaterfallTop");
  m_waterfallBottom->setObjectName ("actionDubxWaterfallBottom");
  m_waterfallWindow->setObjectName ("actionDubxWaterfallWindow");
  m_waterfallTop->setToolTip (tr ("Spectrum and waterfall in the main window, above the decoded messages"));
  m_waterfallBottom->setToolTip (tr ("Spectrum and waterfall in the main window, under the decoded messages"));
  m_waterfallWindow->setToolTip (tr ("Spectrum and waterfall in their own window, as in WSJT-X"));
  for (auto * a : {m_waterfallTop, m_waterfallBottom, m_waterfallWindow})
    {
      a->setCheckable (true);
      m_waterfallGroup->addAction (a);
    }
  connect (m_waterfallTop, &QAction::triggered, this, [this] {setWaterfall (Waterfall::Top);});
  connect (m_waterfallBottom, &QAction::triggered, this, [this] {setWaterfall (Waterfall::Bottom);});
  connect (m_waterfallWindow, &QAction::triggered, this, [this] {setWaterfall (Waterfall::Window);});

  auto * looks = menu->addMenu (tr ("Look"));
  looks->setObjectName ("menuDubxLook");
  m_lookGroup = new QActionGroup {this};
  m_lookGroup->setExclusive (true);
  struct {DubxTheme::Look look; QString text; char const * name;} const entries[] = {
    {DubxTheme::Look::Dark, tr ("DUBX dark"), "actionDubxLookDark"},
    {DubxTheme::Look::Light, tr ("DUBX light"), "actionDubxLookLight"},
    {DubxTheme::Look::Classic, tr ("Classic (WSJT-X)"), "actionDubxLookClassic"},
  };
  for (auto const& entry : entries)
    {
      auto * a = looks->addAction (entry.text);
      a->setObjectName (entry.name);
      a->setCheckable (true);
      a->setData (static_cast<int> (entry.look));
      m_lookGroup->addAction (a);
      connect (a, &QAction::triggered, this, [this, a] {
          Q_EMIT lookRequested (a->data ().toInt ());
          syncMenu ();
        });
    }
  looks->addSeparator ();
  m_animations = looks->addAction (tr ("Animations"));
  m_animations->setObjectName ("actionDubxAnimations");
  m_animations->setCheckable (true);
  m_animations->setToolTip (tr ("Smooth button highlights and the breathing Monitor / Enable Tx buttons.\n"
                                "Switched off on its own in a remote desktop session."));
  connect (m_animations, &QAction::toggled, this, [this] (bool on) {Q_EMIT animationsRequested (on);});
  syncMenu ();
}

void DubxShell::syncMenu ()
{
  if (!m_waterfallTop) return;
  bool const layout = m_built;
  for (auto * a : {m_waterfallTop, m_waterfallBottom})
    {
      a->setEnabled (layout);
    }
  auto * current = !layout ? m_waterfallWindow
    : m_waterfall == Waterfall::Top ? m_waterfallTop
    : m_waterfall == Waterfall::Bottom ? m_waterfallBottom : m_waterfallWindow;
  current->setChecked (true);
  for (auto * a : m_lookGroup->actions ())
    {
      if (a->data ().toInt () == static_cast<int> (DubxTheme::look ())) a->setChecked (true);
    }
  QSignalBlocker blocker {m_animations};
  m_animations->setChecked (m_settings->value (QString {settingsGroup} + '/' + DubxTheme::animationsKey (), true).toBool ());
  m_animations->setEnabled (DubxTheme::modern ());
}

void DubxShell::themeChanged ()
{
  if (!m_built) {syncMenu (); return;}
  applyRoles ();
  m_window->update ();
  syncMenu ();
}

void DubxShell::saveSettings ()
{
  m_settings->beginGroup (settingsGroup);
  m_settings->setValue (DubxTheme::waterfallKey (), toString (m_waterfall));
  // only a split the operator made is kept; without one the next start follows the window again
  if (m_built && m_splitterUser) m_settings->setValue (splitterKey, m_centreSplitter->saveState ());
  else if (m_built) m_settings->remove (splitterKey);
  if (m_built) m_settings->setValue (wfFoldedKey, m_wfControlsFolded);
  m_settings->endGroup ();
}

void DubxShell::release ()
{
  // (the waterfall's controls go home from their panel before anything is taken apart)
  if (m_wfPanel) m_wfPanel->hide ();
  closeWfPanel ();
  if (!m_wideGraph || !m_wideGraph->embedded ()) return;
  // the waterfall belongs to the main window's QScopedPointer, not to the host widget
  m_wideGraph->removeEventFilter (this);
  m_wideGraph->hide ();
  if (auto * l = m_waterfallHost ? m_waterfallHost->layout () : nullptr) l->removeWidget (m_wideGraph);
  m_wideGraph->setParent (nullptr);
}

// ---- the responsive layout (the breakpoints and the reasons are at the top of the file)

void DubxShell::addFold (QWidget * w, QWidget * section, FoldTrigger trigger)
{
  if (!w || !w->parentWidget () || !section) return;
  auto * home = qobject_cast<QBoxLayout *> (parentLayoutOf (w->parentWidget ()->layout (), w));
  if (!home) return;
  int const index = home->indexOf (w);
  if (index < 0) return;
  m_folds.append (Fold {w, home, index, home->stretch (index), home->itemAt (index)->alignment (),
                        section, trigger, false});
}

QString DubxShell::layoutState () const
{
  static char const * const widths[] = {"narrow", "compact", "normal", "wide"};
  static char const * const heights[] = {"low", "short", "medium", "tall"};
  int folded = 0;
  for (auto const& f : m_folds) if (f.folded) ++folded;
  return QString {"class=%1/%2 rail=%3 qso=%4 decodes=%5 wfControls=%6 folded=%7"}
    .arg (m_widthClass < 0 ? "-" : widths[m_widthClass], m_heightClass < 0 ? "-" : heights[m_heightClass],
          m_railSlim ? "slim" : "full")
    .arg (m_qsoMode == QsoTwoColumns ? "2" : m_qsoMode == QsoPaged ? "paged" : "1")
    .arg (m_rxDocked ? "docked" : m_decodeTabsOn ? "tabs" : "panes", m_wfControlsFolded ? "folded" : "own")
    .arg (folded);
}

void DubxShell::adapt (bool force)
{
  if (!m_built) return;
  auto const size = m_window->size ();
  int const w = classify (size.width (), widthBreaks, force ? -1 : m_widthClass, classMargin);
  int const h = classify (size.height (), heightBreaks, force ? -1 : m_heightClass, classMargin);
  if (!force && w == m_widthClass && h == m_heightClass) return;
  bool const first = m_widthClass < 0;
  m_widthClass = w;
  m_heightClass = h;
  m_qsoDemoted = false;
  applyLayout (!first && !force);
}

void DubxShell::applyLayout (bool animate)
{
  if (!m_built || m_widthClass < 0) return;
  if (animate) crossFade ();
  m_window->setUpdatesEnabled (false);
  // too high for the window: two columns where there is the width of two, else two pages
  applyQsoMode (m_heightClass >= Tall && !m_qsoDemoted ? QsoOneColumn
                : m_widthClass >= Normal ? QsoTwoColumns : QsoPaged);
  // (the second decode pane docks under the two columns once the panel is seen to have the
  // room, the paged panel splits its first page when that is too high: checkQsoFit)
  m_rxDockRefused = false;
  if (m_qsoMode == QsoOneColumn || m_heightClass < Short) applyRxDock (false);
  if (m_qsoSplit)
    {
      QSignalBlocker blocker {m_qsoPager};
      m_qsoPager->removeTab (0);
      m_qsoSplit = false;
    }
  applyQsoPage ();
  // the station's row of buttons sets the least width of the panel's first column (in a mode
  // that shows the station: the beacon modes and FreqCal hide it, their panel is narrower)
  if (m_rightGrid && m_parts.dxControls)
    m_rightGrid->setColumnMinimumWidth (0, m_parts.dxControls->isHidden () ? 0 : m_parts.dxControls->sizeHint ().width ());
  m_beaconRowKept = false;
  applyBeaconPage ();
  // a low window: closer gaps, every line counts
  bool const low = m_heightClass == Low;
  if (m_rightGrid)
    {
      m_rightGrid->setContentsMargins (10, low ? 4 : 8, 10, low ? 4 : 8);
      m_rightGrid->setVerticalSpacing (low ? 4 : 6);
    }
  if (m_qsoStation && m_qsoStation->layout ()) m_qsoStation->layout ()->setSpacing (low ? 4 : 6);
  if (auto * grid = m_parts.qsoRow && m_parts.qsoRow->count () ? qobject_cast<QGridLayout *> (m_parts.qsoRow->itemAt (0)->layout ()) : nullptr)
    {
      if (m_qsoGridSpacing == -2) m_qsoGridSpacing = grid->verticalSpacing ();
      grid->setVerticalSpacing (low ? qMin (3, qMax (0, m_qsoGridSpacing)) : m_qsoGridSpacing);
    }
  if (m_content && m_content->layout ()) m_content->layout ()->setSpacing (low ? 4 : 8);
  if (m_actionHolder && m_actionHolder->layout ()) m_actionHolder->layout ()->setContentsMargins (8, low ? 4 : 8, 8, 0);
  // eight modes: one row, or two even ones
  if (auto * modes = m_parts.modeButtons ? dynamic_cast<DubxFlowLayout *> (m_parts.modeButtons->layout ()) : nullptr)
    modes->setMaxColumns (m_widthClass <= Compact ? 4 : 0);
  applyRail (m_widthClass <= Compact || (m_qsoMode == QsoTwoColumns && m_widthClass < Wide));
  applyWaterfallControls ();
  for (auto * heading : m_actionCaptions) heading->setVisible (m_heightClass > Low);
  applyFolds ();
  m_window->setUpdatesEnabled (true);
  QTimer::singleShot (0, this, [this] {
      checkQsoFit ();
      syncRightWidth ();
      checkCentre ();
      applyWaterfallControls ();        // (the centre has its width now)
      applyDefaultSplit ();
    });
}

void DubxShell::checkQsoFit ()
{
  if (!m_built || m_widthClass < 0 || !m_right || !m_rightScroll || !m_rightScroll->isVisible ()) return;
  int const room = m_rightScroll->height ();
  if (room <= 0) return;
  bool changed = false;
  // the beacon page in one column (a narrow window) is higher than the window: two columns
  // again, the panel is wide rather than scrolled
  if (m_beaconRow && m_beaconPage && qobject_cast<QStackedWidget *> (m_parts.stack)
      && static_cast<QStackedWidget *> (m_parts.stack)->currentWidget () == m_beaconPage)
    {
      if (m_beaconRow->direction () == QBoxLayout::TopToBottom && m_right->minimumSizeHint ().height () > room)
        {
          m_beaconRowKept = true;
          applyBeaconPage ();
          changed = true;
        }
      else if (m_beaconRowKept && m_widthClass <= Compact)
        {
          // (FST4W has more of these controls than WSPR: back in one column once it fits)
          int column = m_beaconRow->spacing () * qMax (0, m_beaconRow->count () - 1);
          for (int i = 0; i < m_beaconRow->count (); ++i) column += m_beaconRow->itemAt (i)->minimumSize ().height ();
          int const around = m_right->minimumSizeHint ().height () - m_beaconRow->minimumSize ().height ();
          if (column + around + classMargin <= room)
            {
              m_beaconRowKept = false;
              applyBeaconPage ();
              changed = true;
            }
        }
    }
  // one column that is too high after all (Q65 has more QSO controls than DUB, the class is
  // drawn for DUB): two columns or two pages, as in the next lower class
  if (m_qsoDemoted && m_heightClass >= Tall && m_qsoColumnNeed > 0 && room >= m_qsoColumnNeed + classMargin)
    {
      // the window has grown: the column fits again
      m_qsoDemoted = false;
      applyRxDock (false);
      applyQsoMode (QsoOneColumn);
      applyRail (m_widthClass <= Compact);
      changed = true;
    }
  if (m_qsoMode == QsoOneColumn && !m_qsoDemoted && m_right->minimumSizeHint ().height () > room)
    {
      auto * pages = qobject_cast<QStackedWidget *> (m_parts.stack);
      if (pages && pages->currentIndex () == 0)
        {
          m_qsoDemoted = true;
          m_qsoColumnNeed = m_right->minimumSizeHint ().height ();
          applyQsoMode (m_widthClass >= Normal ? QsoTwoColumns : QsoPaged);
          applyRail (m_widthClass <= Compact || (m_qsoMode == QsoTwoColumns && m_widthClass < Wide));
          changed = true;
        }
    }
  // the second decode pane goes under the two columns, or under the pages, only where it has
  // the room (the QSO controls of Q65 are higher than those of DUB)
  bool const dockable = m_qsoMode != QsoOneColumn && m_heightClass >= Short && m_rxPane;
  // (sent back for want of room: tried again once the panel's own height has changed, that
  // is in another mode)
  if (m_rxDockRefused && !m_rxDocked && qAbs (m_right->minimumSizeHint ().height () - m_rxDockNeed) >= 8)
    m_rxDockRefused = false;
  if (m_rxDocked && (!dockable || m_right->minimumSizeHint ().height () > room))
    {
      applyRxDock (false);
      m_rxDockRefused = dockable;
      m_rxDockNeed = m_right->minimumSizeHint ().height ();
      changed = true;
    }
  else if (!m_rxDocked && dockable && !m_rxDockRefused && !m_rxPane->isHidden ())
    {
      // (as a tab the pane has no title line: it gets it back under the panel)
      int title = 0;
      if (m_decodeTabsOn && !m_decodeTitles.isEmpty ()) title = m_decodeTitles.last ()->sizeHint ().height ();
      if (m_right->minimumSizeHint ().height () + m_rxPane->minimumSizeHint ().height () + title
          + m_rightGrid->verticalSpacing () + 8 <= room)
        {
          applyRxDock (true);
          changed = true;
        }
    }
  // a first page higher than the window: the station gets a page of its own, the page with
  // the frequencies stays the one in view
  if (m_qsoMode == QsoPaged && !m_qsoSplit && m_qsoPager->currentIndex () == 0
      && m_right->minimumSizeHint ().height () > room)
    {
      m_qsoSplit = true;
      {
        QSignalBlocker blocker {m_qsoPager};
        m_qsoPager->insertTab (0, tr ("Station"));
        m_qsoPager->setCurrentIndex (1);
      }
      changed = true;
    }
  if (changed)
    {
      applyQsoPage ();
      QTimer::singleShot (0, this, [this] {
          syncRightWidth ();
          checkCentre ();
        });
    }
}

// The page of the beacon modes has two columns: the frequencies and the timing, and the
// options with Tx Next and the power.  A window too narrow to give them and the centre their
// widths has them one under the other (the waterfall and the decodes get the width), as long
// as that column is not higher than the window.
void DubxShell::applyBeaconPage ()
{
  auto * pages = qobject_cast<QStackedWidget *> (m_parts.stack);
  bool const beacon = pages && m_beaconPage && pages->currentWidget () == m_beaconPage;
  if (m_qsoTitle)
    {
      auto const title = beacon ? tr ("Beacon") : tr ("QSO");
      if (m_qsoTitle->text () != title) m_qsoTitle->setText (title);
    }
  if (!m_beaconRow || !m_beaconPage) return;
  bool const low = m_heightClass == Low;
  int const gap = low ? 4 : 6;
  if (m_beaconRow->spacing () != gap) m_beaconRow->setSpacing (gap);
  for (auto * column : m_beaconPage->findChildren<QVBoxLayout *> ())
    if (column->spacing () != gap) column->setSpacing (gap);
  // the box of the band hopping schedule is as wide as its title with the check box
  for (auto * box : m_beaconPage->findChildren<QGroupBox *> ())
    {
      QStyleOptionGroupBox option;
      option.initFrom (box);
      int need = box->fontMetrics ().horizontalAdvance (QString {box->title ()}.remove ('&')) + 2 * 10 + 2 * 4 + 4;
      if (box->isCheckable ())
        need += box->style ()->pixelMetric (QStyle::PM_IndicatorWidth, &option, box)
          + box->style ()->pixelMetric (QStyle::PM_CheckBoxLabelSpacing, &option, box);
      if (box->minimumWidth () != need) box->setMinimumWidth (need);
    }
  auto const direction = m_widthClass <= Compact && !m_beaconRowKept ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
  if (m_beaconRow->direction () != direction)
    {
      m_beaconRow->setDirection (direction);
      m_beaconRow->invalidate ();
      if (auto * l = m_right ? m_right->layout () : nullptr) l->invalidate ();
    }
}

// The column headings are the head of the pane's table.  Where they are wider than the pane
// the text gets their width as its own: its sideways scroll bar is there from the first line
// (also in an empty pane), and the headings are drawn moved by its value (eventFilter), so
// every column can be brought into view with its heading over it.
void DubxShell::syncHeadings ()
{
  m_headingsQueued = false;
  for (auto const& h : m_headings)
    {
      if (!h.label || !h.text) continue;
      int const need = h.label->isHidden () || h.label->text ().isEmpty () ? 0
        : h.label->fontMetrics ().horizontalAdvance (h.label->text ()) + h.label->fontMetrics ().averageCharWidth ();
      // (the view's width with the upright scroll bar in it: no flicker as the bar comes and goes)
      int const view = h.text->viewport ()->width ()
        - (h.text->verticalScrollBar ()->isVisible () ? 0 : h.text->verticalScrollBar ()->sizeHint ().width ());
      if (need > view && view > 0)
        {
          if (h.text->lineWrapMode () != QTextEdit::FixedPixelWidth || h.text->lineWrapColumnOrWidth () != need)
            {
              h.text->setLineWrapColumnOrWidth (need);
              h.text->setLineWrapMode (QTextEdit::FixedPixelWidth);
            }
        }
      else if (h.text->lineWrapMode () != QTextEdit::WidgetWidth)
        {
          h.text->setLineWrapMode (QTextEdit::WidgetWidth);
        }
      h.label->update ();
    }
}

void DubxShell::applyRail (bool slim)
{
  if (!m_rail || slim == m_railSlim) return;
  m_railSlim = slim;
  if (!m_meterScale)
    if (auto * meter = m_window->findChild<QWidget *> ("signal_meter_widget"))
      for (auto * part : meter->findChildren<QWidget *> (QString {}, Qt::FindDirectChildrenOnly))
        if (!qobject_cast<QLabel *> (part) && QByteArray {part->metaObject ()->className ()} == "QWidget")
          m_meterScale = part;       // the dB scale beside the bar
  // (without the scale it is the bar that takes the rail's height)
  if (auto * meter = m_window->findChild<QWidget *> ("signal_meter_widget"))
    for (auto * part : meter->findChildren<QWidget *> (QString {}, Qt::FindDirectChildrenOnly))
      if (QByteArray {part->metaObject ()->className ()} == "MeterWidget")
        part->setSizePolicy (QSizePolicy::Minimum, slim ? QSizePolicy::Expanding : QSizePolicy::Minimum);
  // slim: the bar, its reading and the Pwr slider; the caption and the dB scale go
  if (m_railCaption) m_railCaption->setVisible (!slim);
  if (m_meterScale) m_meterScale->setVisible (!slim);
  int const margin = slim ? 4 : 8;
  if (auto * l = m_rail->layout ()) l->setContentsMargins (margin, margin, margin, margin);
}

void DubxShell::applyQsoMode (int mode)
{
  auto * row = m_parts.qsoRow;
  auto * pages = qobject_cast<QStackedWidget *> (m_parts.stack);
  if (!m_rightGrid || !m_qsoTabs || !row || !m_qsoStation || !m_qsoPager) return;
  if (!pages || pages->currentIndex () != 0) mode = QsoOneColumn;    // the QSO page only
  // a mode without a station (FreqCal: the main window hides it, and the messages with it) has
  // nothing to put in a second column or on a second page
  bool const noStation = m_parts.dxControls && m_parts.dxControls->isHidden ();
  if (noStation) mode = QsoOneColumn;
  if (mode != m_qsoMode)
    {
      // (a widget loses its show state when it changes parents: keep what the mode set)
      bool const hidden = noStation || (m_qsoMode == QsoPaged ? m_qsoTabsHidden : m_qsoTabs->isHidden ());
      if (m_qsoMode == QsoOneColumn) row->removeWidget (m_qsoTabs);
      else m_rightGrid->removeWidget (m_qsoTabs);
      // the messages: over the frequencies in the page, beside the rest in the panel's second
      // column, or as the panel's second page
      if (mode == QsoOneColumn) row->addWidget (m_qsoTabs, 2);
      else if (mode == QsoTwoColumns) m_rightGrid->addWidget (m_qsoTabs, 0, 1, 4, 1);
      else m_rightGrid->addWidget (m_qsoTabs, 2, 0);
      m_qsoTabsHidden = hidden;
      m_qsoMode = mode;
      m_qsoTabs->setVisible (!hidden);
    }
  applyQsoPage ();
  if (auto * l = m_right->layout ()) l->invalidate ();
}

void DubxShell::applyQsoPage ()
{
  if (!m_qsoPager || !m_qsoStation || !m_qsoTabs || !m_qsoDxWrap) return;
  bool const paged = m_qsoMode == QsoPaged;
  // the pages: QSO (station and frequencies) | Transmit, or, when the first is too high for
  // the window, Station | QSO (frequencies) | Transmit
  int const page = m_qsoPager->currentIndex ();
  int const last = m_qsoPager->count () - 1;
  bool const station = !paged || page == 0;
  bool const frequencies = !paged || page == (m_qsoSplit ? 1 : 0);
  m_qsoPager->setVisible (paged);
  // (the title gives its line to the pane docked under the columns when the window is short)
  if (m_qsoTitle) m_qsoTitle->setVisible (!paged && m_heightClass > Low && !(m_rxDocked && m_heightClass == Short));
  m_qsoDxWrap->setVisible (station);
  m_parts.stack->setVisible (frequencies);
  m_qsoStation->setVisible (station || frequencies);
  if (paged) m_qsoTabs->setVisible (page == last && !m_qsoTabsHidden);
}

void DubxShell::applyRxDock (bool dock)
{
  auto * panes = qobject_cast<QSplitter *> (m_parts.decodesSplitter);
  if (!panes || !m_rightGrid) return;
  if (!m_rxPane && panes->count () > 1) m_rxPane = panes->widget (1);
  if (!m_rxPane || dock == m_rxDocked) return;
  // (a widget loses its show state when it changes parents: keep what the mode set)
  bool const hidden = m_rxPane->isHidden ();
  if (dock)
    {
      // the messages with my call, under the QSO they belong to: both panes in view, no tabs
      applyDecodeTabs (false);
      m_rightGrid->addWidget (m_rxPane, 4, 0, 1, 2);
      m_rightGrid->setRowStretch (3, 0);
      m_rightGrid->setRowStretch (4, 1);
    }
  else
    {
      m_rightGrid->removeWidget (m_rxPane);
      m_rightGrid->setRowStretch (3, 1);
      m_rightGrid->setRowStretch (4, 0);
      panes->addWidget (m_rxPane);
      panes->setSizes ({1, 1});
    }
  m_rxDocked = dock;
  m_rxPane->setVisible (!hidden);
  if (auto * l = m_right->layout ()) l->invalidate ();
}

void DubxShell::applyWaterfallControls ()
{
  if (!m_built || !m_wideGraph || m_heightClass < 0) return;
  auto * box = m_wideGraph->findChild<QCheckBox *> ("cbControls");
  if (!box) return;
  // a low window, or a centre too narrow for their rows: the plot keeps the height, the
  // controls wait behind their check box
  if (m_wfPanel && m_wfPanel->isVisible ()) m_wfPanel->hide ();
  closeWfPanel ();
  bool const fold = m_wideGraph->embedded () && (m_heightClass <= Short || !wfControlsInline ());
  // the lowest window has no height for the box's strip either: there it is in More (and beside
  // the controls whenever they are open)
  if (auto * bar = m_wideGraph->findChild<QWidget *> ("wfControlsBar"))
    bar->setVisible (!m_wideGraph->embedded () || m_heightClass > Low || (box->isChecked () && !fold));
  m_adapting = true;
  if (fold && box->isChecked ())
    {
      m_wfControlsFolded = true;
      box->setChecked (false);
    }
  else if (!fold && m_wfControlsFolded)
    {
      m_wfControlsFolded = false;
      box->setChecked (true);
    }
  m_adapting = false;
}

namespace
{
  // The name of a decode pane for a tab too narrow for its whole title (the title stays in the
  // tooltip); empty when the title is not one of the main window's.
  QString briefDecodeTitle (QString const& title)
  {
    static char const * const names[][2] = {
      {QT_TRANSLATE_NOOP ("MainWindow", "Band Activity"), QT_TRANSLATE_NOOP ("DubxShell", "Band")},
      {QT_TRANSLATE_NOOP ("MainWindow", "Rx Frequency"), QT_TRANSLATE_NOOP ("DubxShell", "Rx freq.")},
      {QT_TRANSLATE_NOOP ("MainWindow", "Decodes containing My Call"), QT_TRANSLATE_NOOP ("DubxShell", "My call")},
      {QT_TRANSLATE_NOOP ("MainWindow", "Single-Period Decodes"), QT_TRANSLATE_NOOP ("DubxShell", "Single")},
      {QT_TRANSLATE_NOOP ("MainWindow", "Average Decodes"), QT_TRANSLATE_NOOP ("DubxShell", "Average")},
      {QT_TRANSLATE_NOOP ("MainWindow", "All Decodes"), QT_TRANSLATE_NOOP ("DubxShell", "All")},
      {QT_TRANSLATE_NOOP ("MainWindow", "QSO Frequency"), QT_TRANSLATE_NOOP ("DubxShell", "QSO freq.")},
      {QT_TRANSLATE_NOOP ("MainWindow", "Tx Messages"), QT_TRANSLATE_NOOP ("DubxShell", "Tx")},
    };
    for (auto const& name : names)
      if (title == QCoreApplication::translate ("MainWindow", name[0]))
        return QCoreApplication::translate ("DubxShell", name[1]);
    auto const callers = QCoreApplication::translate ("MainWindow", "Stations calling DXpedition %1");
    auto const head = callers.left (callers.indexOf ("%1")).trimmed ();
    if (!head.isEmpty () && title.startsWith (head)) return QCoreApplication::translate ("DubxShell", "Callers");
    return {};
  }
}

void DubxShell::syncDecodeTabs ()
{
  if (!m_decodeTabs) return;
  int const count = qMin (2, m_decodeTitles.size ());
  // Whole titles while both fit the bar with their marks; the bar never cuts a title short
  // where a short name is known.  (The room besides the text is the sheet's padding.)
  struct Peek : QTabBar {using QTabBar::tabSizeHint;};
  auto const fm = m_decodeTabs->fontMetrics ();
  QString const mark = QString {QChar {0x25CF}} + ' ';
  int need = 0;
  for (int i = 0; i < count; ++i)
    {
      int const around = static_cast<Peek const *> (m_decodeTabs)->tabSizeHint (i).width ()
        - fm.horizontalAdvance (m_decodeTabs->tabText (i));
      need += qMax (0, around) + fm.horizontalAdvance (mark + m_decodeTitles[i]->text ());
    }
  bool const brief = m_decodeTabs->width () > 0 && need + 4 > m_decodeTabs->width ();
  for (int i = 0; i < count; ++i)
    {
      auto const title = m_decodeTitles[i]->text ();
      auto name = brief ? briefDecodeTitle (title) : title;
      if (name.isEmpty ()) name = title;
      auto const text = m_decodeUnseen[i] ? mark + name : name;
      if (m_decodeTabs->tabText (i) != text) m_decodeTabs->setTabText (i, text);
      if (m_decodeTabs->tabToolTip (i) != title) m_decodeTabs->setTabToolTip (i, title);
    }
}

void DubxShell::selectDecodeTab (int index)
{
  auto * panes = qobject_cast<QSplitter *> (m_parts.decodesSplitter);
  if (!panes || panes->count () < 2 || !m_decodeTabsOn || index < 0 || index > 1) return;
  m_decodeUnseen[index] = false;
  panes->setSizes (index == 0 ? QList<int> {1, 0} : QList<int> {0, 1});
  syncDecodeTabs ();
}

void DubxShell::applyDecodeTabs (bool tabs)
{
  auto * panes = qobject_cast<QSplitter *> (m_parts.decodesSplitter);
  if (!panes || panes->count () < 2 || !m_decodeTabs) return;
  bool const single = panes->widget (0)->isHidden () || panes->widget (1)->isHidden ();
  bool const was = m_decodeTabsOn;
  if (tabs && !was)
    {
      m_decodeSplit = panes->sizes ();
      m_decodeHandle = panes->handleWidth ();
    }
  m_decodeTabsOn = tabs;
  bool const bar = tabs && !single;
  if (m_decodeTabs->isHidden () == bar) m_decodeTabs->setVisible (bar);
  for (auto * title : m_decodeTitles)
    {
      // (not hidden: the main window shows and hides the titles itself)
      int const h = bar ? 0 : QWIDGETSIZE_MAX;
      if (title->maximumHeight () != h) title->setMaximumHeight (h);
    }
  if (tabs)
    {
      syncDecodeTabs ();
      if (!was)
        {
          panes->setChildrenCollapsible (true);
          panes->setHandleWidth (0);
          selectDecodeTab (m_decodeTabs->currentIndex ());
          m_decodeTabsTimer->start ();
        }
    }
  else
    {
      m_decodeTabsTimer->stop ();
      auto sizes = was ? m_decodeSplit : panes->sizes ();
      // (also heals a pane left at no width by an earlier session)
      if (!single && (sizes.size () != 2 || sizes[0] <= 0 || sizes[1] <= 0)) sizes = {1, 1};
      if (was) panes->setHandleWidth (m_decodeHandle);
      if (was || sizes != panes->sizes ()) panes->setSizes (sizes);
    }
}

void DubxShell::checkCentre ()
{
  if (!m_built || !m_decodesCard || m_widthClass < 0 || !m_decodesCard->isVisible ()) return;
  int const width = m_decodesCard->width ();
  bool const narrow = m_centreNarrow ? width < decodePanesFrom : width < decodeTabsBelow;
  bool const tabs = narrow && !m_rxDocked;
  if (narrow == m_centreNarrow && tabs == m_decodeTabsOn) return;
  m_centreNarrow = narrow;
  if (tabs != m_decodeTabsOn) applyDecodeTabs (tabs);
  applyFolds ();
}

void DubxShell::applyFolds ()
{
  bool any = false;
  bool moved = false;
  for (auto& f : m_folds)
    {
      if (!f.widget) continue;
      bool const want = f.trigger == FoldCompact ? m_widthClass <= Compact
        : f.trigger == FoldNarrow ? m_widthClass == Narrow : m_centreNarrow;
      if (want != f.folded)
        {
          moved = true;
          // (a widget loses its show state when it changes parents: keep what the mode set)
          bool const hidden = f.widget->isHidden ();
          if (want)
            {
              f.home->removeWidget (f.widget);
              f.section->layout ()->addWidget (f.widget);
            }
          else
            {
              f.section->layout ()->removeWidget (f.widget);
              f.home->insertWidget (qMin (f.index, f.home->count ()), f.widget, f.stretch, f.alignment);
            }
          f.widget->setVisible (!hidden);
          f.folded = want;
        }
      any = any || f.folded;
    }
  // (the waterfall's controls, folded in a short window, are in the panel too)
  bool const waterfall = m_wideGraph && m_wideGraph->embedded () && m_heightClass >= 0 && m_heightClass <= Short;
  if (m_wfControlsProxy) m_wfControlsProxy->setVisible (waterfall);
  any = any || waterfall;
  if (m_moreGroup && m_moreGroup->isHidden () == any) m_moreGroup->setVisible (any);
  if (m_decodingCaption) m_decodingCaption->setVisible (!m_centreNarrow);
  // an open More panel whose controls have just moved is out of date: it closes (it is laid
  // out when it opens)
  if ((!any || moved) && m_morePanel && m_morePanel->isVisible ()) m_morePanel->hide ();
}

void DubxShell::showOverflow ()
{
  if (!m_morePanel || !m_more) return;
  for (auto * section : m_moreSections)
    {
      // a section with nothing to show (the mode hides its controls) takes no room
      bool any = false;
      for (auto const& f : m_folds)
        any = any || (f.folded && f.section == section && f.widget && !f.widget->isHidden ());
      if (section == m_viewSection && m_wfControlsProxy && !m_wfControlsProxy->isHidden ()) any = true;
      section->setVisible (any);
    }
  // (shown and hidden while the panel is closed: its layouts have to count again)
  for (auto * section : m_moreSections)
    {
      if (section->layout ()) section->layout ()->invalidate ();
      section->updateGeometry ();
    }
  m_morePanel->layout ()->invalidate ();
  m_morePanel->layout ()->activate ();
  m_morePanel->adjustSize ();
  auto const size = m_morePanel->sizeHint ().expandedTo (QSize {m_more->width (), 0});
  m_morePanel->resize (size);
  // over the button, its right edge on the button's
  auto at = m_more->mapToGlobal (QPoint {m_more->width () - size.width (), -size.height () - 6});
  if (auto * screen = m_window->screen ())
    {
      auto const area = screen->availableGeometry ();
      at.setX (qMax (area.left (), qMin (at.x (), area.right () + 1 - size.width ())));
      at.setY (qMax (area.top (), at.y ()));
    }
  m_morePanel->move (at);
  m_morePanel->show ();
}

void DubxShell::crossFade ()
{
  auto * central = m_window->centralWidget ();
  if (!central || !m_window->isVisible () || !DubxTheme::animations ()) return;
  if (central->findChild<QLabel *> ("dubxLayoutFade", Qt::FindDirectChildrenOnly)) return;   // one at a time
  // cheap only: not a picture of a 4K window
  double const ratio = central->devicePixelRatioF ();
  if (central->width () * ratio * central->height () * ratio > 4.2e6) return;
  // the picture of the old arrangement, over the new one, fading out
  auto * veil = new QLabel {central};
  veil->setObjectName ("dubxLayoutFade");
  veil->setAttribute (Qt::WA_TransparentForMouseEvents);
  veil->setAlignment (Qt::AlignLeft | Qt::AlignTop);
  veil->setPixmap (central->grab ());
  veil->setGeometry (central->rect ());
  auto * effect = new QGraphicsOpacityEffect {veil};
  veil->setGraphicsEffect (effect);
  veil->show ();
  veil->raise ();
  auto * fade = new QPropertyAnimation {effect, "opacity", veil};
  fade->setDuration (180);
  fade->setStartValue (1.);
  fade->setEndValue (0.);
  fade->setEasingCurve (QEasingCurve::OutCubic);
  connect (fade, &QPropertyAnimation::finished, veil, &QObject::deleteLater);
  QTimer::singleShot (600, veil, &QObject::deleteLater);    // whatever happens to the animation
  fade->start ();
}

void DubxShell::applyRoles ()
{
  auto const& c = DubxTheme::colors ();
  auto set = [] (QList<QWidget *> const& widgets, QColor const& accent, bool pulse, int period) {
    for (auto * w : widgets)
      {
        w->setProperty ("dubxAccent", accent);
        w->setProperty ("dubxPulse", pulse);
        w->setProperty ("dubxPulsePeriod", period);
        w->update ();
      }
  };
  set (m_parts.monitor, c.ok, true, 1800);
  set (m_parts.transmit, c.tx, true, 1200);
  set (m_parts.decode, c.rx, false, 0);
  if (m_parts.modeButtons)
    for (auto * b : m_parts.modeButtons->findChildren<QPushButton *> ())
      b->setProperty ("dubxAccent", c.rx);
  // DUB standard / wide: lit in the receive colour while wide reception is on
  if (m_window)
    if (auto * wide = m_window->findChild<QPushButton *> ("dubWideModeSwitch"))
      {
        wide->setProperty ("dubxAccent", c.rx);
        wide->update ();
      }
}

namespace
{
  // A spin box wide enough for its own value text under the DUBX sheet.
  void widenSpinBox (QSpinBox * sb)
  {
    auto const fm = sb->fontMetrics ();
    int text = 0;
    for (int v : {sb->minimum (), sb->maximum ()})
      text = qMax (text, fm.horizontalAdvance (sb->prefix () + QString::number (v) + sb->suffix ()));
    int const need = text + 7 + 7 + 20 + 8;      // the sheet's padding, the arrows (20 px in DubxTheme), frame and air
    bool const fixed = sb->minimumWidth () == sb->maximumWidth ();
    if (fixed ? sb->maximumWidth () < need : sb->minimumWidth () < need)
      {
        if (fixed) sb->setFixedWidth (need);
        else sb->setMinimumWidth (need);
      }
  }

  // MainWindow gives the frequency, report and T/R boxes one fixed width from a size hint
  // that leaves the suffix out, and does so again whenever it measures its controls (a font,
  // a look, the text of the CQ check box in the first second after the start): "1500 Hz"
  // came out as "1500 H".  This keeps every spin box at least as wide as its value text,
  // whoever narrows it and whenever.
  class SpinBoxKeeper final
    : public QObject
  {
  public:
    using QObject::QObject;
    bool eventFilter (QObject * o, QEvent * e) override
    {
      if (e->type () == QEvent::Resize && DubxTheme::modern ())
        if (auto * sb = qobject_cast<QSpinBox *> (o)) widenSpinBox (sb);
      return false;
    }
  };
}

void DubxShell::fitWindow ()
{
  if (!m_built) return;
  auto * keeper = findChild<QObject *> (QStringLiteral ("dubxSpinBoxKeeper"), Qt::FindDirectChildrenOnly);
  if (!keeper)
    {
      keeper = new SpinBoxKeeper {this};
      keeper->setObjectName (QStringLiteral ("dubxSpinBoxKeeper"));
    }
  for (auto * sb : m_window->findChildren<QSpinBox *> ())
    {
      sb->installEventFilter (keeper);
      widenSpinBox (sb);
    }
  // the mode is known now: the QSO panel's width is that of the mode's page, not of the
  // page the designer file left current
  syncRightWidth ();
  if (auto * l = m_window->centralWidget () ? m_window->centralWidget ()->layout () : nullptr) l->activate ();
  // the classic window is often 900 px wide; the first time the new layout is shown it
  // gets the room it was drawn for, within the screen
  m_settings->beginGroup (settingsGroup);
  bool const sized = m_settings->value ("DubxLayoutSized", false).toBool ();
  m_settings->setValue ("DubxLayoutSized", true);
  m_settings->endGroup ();
  auto * screen = m_window->screen () ? m_window->screen () : QGuiApplication::primaryScreen ();
  if (!screen) return;
  auto const area = screen->availableGeometry ();
  if (qEnvironmentVariableIsSet ("DUBX_LAYOUT_DEBUG"))
    {
      auto h = [] (QWidget * w) {return QString {"%1x%2"}.arg (w->minimumSizeHint ().width ()).arg (w->minimumSizeHint ().height ());};
      fprintf (stderr, "%s\n", qPrintable (QString {"window %1 content %2 header %3 rail %4 right %5 split %6 wf %7 dec %8 act %9"}
               .arg (h (m_window), h (m_content), h (m_header), h (m_rail), h (m_rightScroll),
                     h (m_centreSplitter), h (m_waterfallHost), h (m_decodesCard), h (m_actionBar))));
    }
  if (qEnvironmentVariableIsSet ("DUBX_LAYOUT_DEBUG"))
    QTimer::singleShot (6000, this, [this] {
        auto h = [] (QWidget * w) {return QString {"%1x%2/%3x%4"}.arg (w->minimumSizeHint ().width ()).arg (w->minimumSizeHint ().height ())
                                     .arg (w->width ()).arg (w->height ());};
        fprintf (stderr, "%s\n", qPrintable (QString {"later: window %1 content %2 header %3 rail %4 right %5 split %6 wf %7 dec %8 act %9"}
                 .arg (h (m_window), h (m_content), h (m_header), h (m_rail), h (m_rightScroll),
                       h (m_centreSplitter), h (m_waterfallHost), h (m_decodesCard), h (m_actionBar)) + " qso " + h (m_right)));
      });
  // a margin round the window on a large screen; on a small one (or at a large display scale)
  // every pixel goes to the layout
  QSize const wanted {area.width () < 1500 ? area.width () : qMin (1640, int (area.width () * .94)),
                      area.height () < 900 ? area.height () : qMin (940, int (area.height () * .92))};
  if (m_window->isMaximized ()) return;
  auto const frame = m_window->frameGeometry ();
  bool const fits = frame.width () <= area.width () && frame.height () <= area.height ();
  if (sized && fits && m_window->width () >= wanted.width () * 3 / 4) return;
  // before the window is shown its frame is not known yet: leave room for a title bar
  int const titleBar = qMax (frame.height () - m_window->height (),
                             m_window->style ()->pixelMetric (QStyle::PM_TitleBarHeight) + 8);
  QSize const room {area.width (), area.height () - titleBar};
  QSize size = wanted;
  if (m_content)
    {
      // on a small screen the layout's least size wins over the margins around the window
      int const chrome = (m_window->menuBar () ? m_window->menuBar ()->sizeHint ().height () : 0)
        + (m_window->statusBar () ? m_window->statusBar ()->sizeHint ().height () : 0) + 8
        + (m_actionHolder ? m_actionHolder->minimumSizeHint ().height () : 0);
      auto const least = m_content->minimumSizeHint () + QSize {0, chrome};
      // (the height only: the width of the QSO panel is not final before the mode is set up)
      size.setHeight (qMax (size.height (), least.height ()));
    }
  if (sized && !fits) size = m_window->size ();   // remembered on a bigger screen: keep what fits
  QRect r {QPoint {}, size.expandedTo (m_window->minimumSizeHint ()).boundedTo (room)};
  r.moveCenter (area.center ());
  r.moveTop (area.top () + titleBar + (room.height () - r.height ())/2);
  m_window->setGeometry (r);
}
