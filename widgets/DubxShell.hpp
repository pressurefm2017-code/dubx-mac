#ifndef DUBX_SHELL_HPP_
#define DUBX_SHELL_HPP_

#include <QObject>
#include <QList>
#include <QPointer>

class QAction;
class QActionGroup;
class QBoxLayout;
class QCheckBox;
class QFrame;
class QPushButton;
class QTabBar;
class QTabWidget;
class QTextEdit;
class QTimer;
class QGridLayout;
class QLabel;
class QLayout;
class QMainWindow;
class QMenu;
class QSettings;
class QSplitter;
class QWidget;
class WideGraph;

// The DUBX main window layout, grouped by meaning:
//   header      the dial frequency, the band (rig status lamp, band buttons) and the modes,
//               the clock;
//   left rail   the input level and the Tx drive;
//   centre      the waterfall with its controls (WideGraph::groupControls) and the decodes
//               with the decode filters, in a splitter;
//   right       the QSO panel: DX station, messages, frequencies and report;
//   bottom      the action bar, receive at the left and transmit at the right; it stays in
//               view when the rest has to scroll.
// Rows of buttons wrap (DubxFlowLayout) instead of overlapping; when the screen is smaller
// than the layout's least size (a large display scale) the layout scrolls.  It is built from
// the widgets of mainwindow.ui (re-parented, never re-created: every objectName, signal and
// test hook stays), once, when a modern look is in force at start-up.
//
// The waterfall (WideGraph) can sit above the decodes, below them, or in its own
// window, chosen live from the View menu.
//
// The layout is responsive: the window's size puts it in a width class and a height class,
// and each class has its own arrangement (the breakpoints, what folds where and why are at
// the top of DubxShell.cpp).
class DubxShell final
  : public QObject
{
  Q_OBJECT

public:
  enum class Waterfall {Top, Bottom, Window};

  // the size classes of the responsive layout, smallest first (see DubxShell.cpp)
  enum WidthClass {Narrow, Compact, Normal, Wide};
  enum HeightClass {Low, Short, Medium, Tall};

  // the pieces of mainwindow.ui that move (named by the caller: object names repeat
  // in the main window's child dialogs)
  struct Parts
  {
    QWidget * decodesSplitter, * lowerPanel, * dialFreq, * utc, * bandControls, * modeButtons,
      * dxControls, * stack, * driveLabel, * drive;
    QLayout * decodeOptions, * bandButtons, * actions, * meterColumn;
    QGridLayout * grid;
    QBoxLayout * qsoRow;
    QList<QWidget *> monitor, transmit, decode;
  };

  DubxShell (QMainWindow *, WideGraph *, QSettings *, Parts const&);
  ~DubxShell () override;

  void build ();                       // no-op in the classic look
  bool built () const {return m_built;}
  void populateViewMenu (QMenu *);
  void themeChanged ();
  void saveSettings ();
  void release ();
  void fitWindow ();                   // after the geometry is restored: room for the new layout                     // before the main window goes: hand the waterfall back

  Waterfall waterfall () const {return m_waterfall;}
  void setWaterfall (Waterfall);

  // the operator asked for the separate window (View > Wide Graph)
  void showWaterfall ();

  int widthClass () const {return m_widthClass;}     // -1 before the first layout
  int heightClass () const {return m_heightClass;}
  QString layoutState () const;        // the classes and what is folded, for the layout audit

  static QString toString (Waterfall);
  static Waterfall waterfallFromString (QString const&);

Q_SIGNALS:
  void lookRequested (int look);       // DubxTheme::Look
  void animationsRequested (bool);

protected:
  bool eventFilter (QObject *, QEvent *) override;

private:
  QWidget * card (char const * name, QLayout * content, QWidget * parent);
  static QLabel * caption (QString const&, QWidget * parent);
  static QWidget * separator (QWidget * parent);
  void placeWaterfall ();
  void syncLowerPanelVisibility ();
  void syncMenu ();
  void applyRoles ();
  void syncRightWidth ();
  void syncAzimuth ();

  // ---- the responsive layout
  enum FoldTrigger {FoldCompact, FoldNarrow, FoldCentre};
  struct Fold                          // a control that moves into the "More" panel
  {
    QPointer<QWidget> widget;
    QBoxLayout * home;                 // where it lives when there is room
    int index;
    int stretch;
    Qt::Alignment alignment;
    QWidget * section;                 // its place in the panel
    FoldTrigger trigger;
    bool folded;
  };
  void addFold (QWidget *, QWidget * section, FoldTrigger);
  void adapt (bool force = false);     // classify the window; re-arrange on a class change
  void applyLayout (bool animate);
  void applyRail (bool slim);
  enum QsoMode {QsoOneColumn, QsoTwoColumns, QsoPaged};
  void applyQsoMode (int mode);
  void applyQsoPage ();
  void applyRxDock (bool dock);
  void checkQsoFit ();
  void applyBeaconPage ();
  void syncHeadings ();
  void applyWaterfallControls ();
  void applyDecodeTabs (bool tabs);
  void selectDecodeTab (int);
  void syncDecodeTabs ();
  void checkCentre ();
  void applyFolds ();
  void showOverflow ();
  void crossFade ();
  void applyDefaultSplit ();
  bool wfControlsInline () const;
  void showWfPanel ();
  void closeWfPanel ();

  QMainWindow * m_window;
  Parts m_parts;
  QPointer<WideGraph> m_wideGraph;
  QSettings * m_settings;
  bool m_built {false};
  Waterfall m_waterfall {Waterfall::Top};

  QWidget * m_bandSeparator {nullptr};
  QWidget * m_bandHolder {nullptr};
  QPointer<QLabel> m_azimuth;
  QWidget * m_content {nullptr};       // everything below the menu bar, in m_contentScroll
  QWidget * m_contentScroll {nullptr};
  QWidget * m_header {nullptr};
  QWidget * m_rail {nullptr};
  QWidget * m_right {nullptr};
  QWidget * m_rightScroll {nullptr};   // the QSO panel scrolls when the screen is lower than it
  QWidget * m_actionBar {nullptr};
  QWidget * m_actionHolder {nullptr};
  QWidget * m_waterfallHost {nullptr};
  QWidget * m_decodesCard {nullptr};
  QSplitter * m_centreSplitter {nullptr};
  QWidget * m_lowerPanel {nullptr};

  QActionGroup * m_lookGroup {nullptr};
  QActionGroup * m_waterfallGroup {nullptr};
  QAction * m_waterfallTop {nullptr};
  QAction * m_waterfallBottom {nullptr};
  QAction * m_waterfallWindow {nullptr};
  QAction * m_animations {nullptr};

  int m_widthClass {-1};
  int m_heightClass {-1};
  QTimer * m_adaptTimer {nullptr};
  QList<Fold> m_folds;
  QPushButton * m_more {nullptr};       // "More": opens the panel of folded controls
  QWidget * m_moreGroup {nullptr};
  QFrame * m_morePanel {nullptr};
  QList<QWidget *> m_moreSections;
  QList<QLabel *> m_actionCaptions;
  QLabel * m_railCaption {nullptr};
  QPointer<QWidget> m_meterScale;
  bool m_railSlim {false};
  QGridLayout * m_rightGrid {nullptr};
  QLabel * m_qsoTitle {nullptr};
  QPointer<QTabWidget> m_qsoTabs;
  QWidget * m_qsoStation {nullptr};     // the station and the frequencies: one page when paged
  QTabBar * m_qsoPager {nullptr};
  int m_qsoMode {QsoOneColumn};
  bool m_qsoTabsHidden {false};
  QPointer<QWidget> m_rxPane;           // the second decode pane; under a two-column QSO panel
  bool m_rxDocked {false};
  bool m_rxDockRefused {false};         // no room under the columns in this mode
  int m_rxDockNeed {0};                 // the panel's height when the pane was sent back
  QWidget * m_qsoDxWrap {nullptr};      // the station alone: a page of its own when the QSO page is too high
  bool m_qsoSplit {false};
  bool m_qsoDemoted {false};            // one column was too high for this window in this mode
  int m_qsoColumnNeed {0};              // the height that column asked for
  int m_qsoGridSpacing {-2};
  bool m_centreNarrow {false};
  QTabBar * m_decodeTabs {nullptr};     // the two decode panes as tabs when the centre is narrow
  QTimer * m_decodeTabsTimer {nullptr};
  QList<QLabel *> m_decodeTitles;
  struct Heading                        // the column headings of a decode pane and its text
  {
    QPointer<QLabel> label;
    QPointer<QTextEdit> text;
  };
  QList<Heading> m_headings;
  bool m_headingsQueued {false};
  QPointer<QWidget> m_beaconPage;       // the stack's page of the WSPR and FST4W controls
  QPointer<QBoxLayout> m_beaconRow;     // its two columns: one under the other in a narrow window
  bool m_beaconRowKept {false};         // one column was too high for this window
  QLabel * m_decodingCaption {nullptr};
  bool m_decodeTabsOn {false};
  bool m_decodeUnseen[2] {false, false};
  QList<int> m_decodeSplit;
  int m_decodeHandle {0};
  QCheckBox * m_wfControlsProxy {nullptr};   // "Waterfall controls" in the More panel
  QWidget * m_viewSection {nullptr};
  bool m_wfControlsFolded {false};      // the waterfall's controls were folded by the layout
  bool m_adapting {false};
  bool m_splitterUser {false};          // the operator has moved the waterfall | decodes handle
  QPointer<QWidget> m_wfControls;       // the waterfall's controls (controls_widget)
  QWidget * m_wfPanel {nullptr};        // ... over the window, when its centre is too narrow for them
};

#endif
