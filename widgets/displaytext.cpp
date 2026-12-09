#include "displaytext.h"

#include <vector>
#include <algorithm>
#include <cmath>

#include <QAudio>
#include <QAudioOutput>
#include <QSound>
#include <QDir>
#include <QCoreApplication>
#include <QTimer>
#include <QMouseEvent>
#include <QDateTime>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextBlock>
#include <QMenu>
#include <QAction>
#include <QListIterator>
#include <QScrollBar>
#include <QToolButton>
#include <QResizeEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QTextLayout>
#include <QMimeData>
#include <QTextDocumentFragment>
#include <QAbstractTextDocumentLayout>
#include <QVector>
#include <QFontMetricsF>
#include <QScopedValueRollback>

#include "Configuration.hpp"
#include "Radio.hpp"
#include "Decoder/decodedtext.h"
#include "Network/LotWUsers.hpp"
#include "models/DecodeHighlightingModel.hpp"
#include "logbook/logbook.h"
#include "Logger.hpp"
#include "DubxTheme.hpp"
#include "DubxHighlight.hpp"

#include "qt_helpers.hpp"
#include "moc_displaytext.cpp"

bool play_CQ = false;
bool play_MyCall = false;
bool play_DXCC = false;
bool play_DXCCOB = false;
bool play_Grid = false;
bool play_GridOB = false;
bool play_Continent = false;
bool play_ContinentOB = false;
bool play_CQZ = false;
bool play_CQZOB = false;
bool play_ITUZ = false;
bool play_ITUZOB = false;
bool muted = false;

using SpecOp = Configuration::SpecialOperatingActivity;

namespace
{
  using RowKind = DubxHighlight::Kind;

  // What a row was asked to look like, kept with the row itself (block and character format
  // properties; they draw nothing).  The modern looks draw the row from them, and a change of
  // look formats the rows again from them.
  enum RowProperty
  {
    SourceBackground = QTextFormat::UserProperty + 0x4458,   // block: the colours given to insertText
    SourceForeground,
    SourceKind,                                              // block: DubxHighlight::Kind
    ChipStart,                                               // block: the key token ("CQ")
    ChipLength,
    TokenBackground,                                         // characters: a callsign highlighted on its own
    TokenForeground,
  };

  // The moment a row came in; goes away with its block.
  struct Arrival final
    : public QTextBlockUserData
  {
    Arrival (qint64 start, int duration) : start_ {start}, duration_ {duration} {}
    qint64 start_;
    int duration_;
  };

  void set_colour_property (QTextFormat& format, int id, QColor const& colour)
  {
    if (colour.isValid ()) format.setProperty (id, colour); else format.clearProperty (id);
  }

  DubxHighlight::RowStyle row_style (QTextBlockFormat const& format, DubxTheme::Look look)
  {
    return DubxHighlight::rowStyle (format.colorProperty (SourceBackground), format.colorProperty (SourceForeground),
                                    static_cast<RowKind> (format.intProperty (SourceKind)), look);
  }

  // black or white, whichever reads on a highlight colour that came without a text colour
  QColor classic_text_on (QColor const& bg)
  {
    double const luma = 0.2126*bg.redF () + 0.7152*bg.greenF () + 0.0722*bg.blueF ();
    return luma > 0.5 ? QColor {Qt::black} : QColor {Qt::white};
  }

  // the key token of a row: the first of the words that stands as a word of the message itself
  int find_key_token (QString const& text, QStringList const& words, int * length)
  {
    auto const end_of_message = text.indexOf (QChar::Nbsp);
    for (auto const& word : words)
      {
        if (word.isEmpty ()) continue;
        int from {0};
        while ((from = text.indexOf (word, from)) >= 0 && (end_of_message < 0 || from < end_of_message))
          {
            auto const end = from + word.size ();
            if ((from == 0 || text.at (from - 1).isSpace ()) && (end == text.size () || text.at (end).isSpace ()))
              {
                *length = word.size ();
                return from;
              }
            from = end;
          }
      }
    return -1;
  }
}

DisplayText::DisplayText(QWidget *parent)
  : QTextEdit(parent)
  , m_config {nullptr}
  , erase_action_ {new QAction {tr ("&Erase"), this}}
  , pressed_button_ {Qt::NoButton}
  , click_state_ {ClickState::None}
  , high_volume_ {false}
  , sticky_scroll_enabled_ {false}
  , following_live_activity_ {true}
  , modified_vertical_scrollbar_max_ {-1}
  , return_to_live_button_ {new QToolButton {viewport ()}}
  , live_scroll_position_ {0}
  , row_kind_ {static_cast<int> (RowKind::Plain)}
  , styled_look_ {static_cast<int> (DubxTheme::look ())}
  , arrival_deadline_ {0}
{
  arrival_clock_.start ();
  arrival_timer_.setParent (this);
  arrival_timer_.setObjectName (QStringLiteral ("dubxArrivalTimer"));
  arrival_timer_.setInterval (16);
  connect (&arrival_timer_, &QTimer::timeout, this, &DisplayText::arrivalTick);
  setReadOnly (true);
  setUndoRedoEnabled (false);
  viewport ()->setCursor (Qt::ArrowCursor);
  setWordWrapMode (QTextOption::NoWrap);

  // max lines to limit heap usage
  document ()->setMaximumBlockCount (5000);

  // context menu erase action
  setContextMenuPolicy (Qt::CustomContextMenu);
  connect (this, &DisplayText::customContextMenuRequested, [this] (QPoint const& position) {
      auto * menu = createStandardContextMenu (position);
      menu->addAction (erase_action_);
      menu->exec (mapToGlobal (position));
      delete menu;
    });
  connect (erase_action_, &QAction::triggered, this, &DisplayText::erase);

  return_to_live_button_->setObjectName (QStringLiteral ("returnToLiveActivityButton"));
  return_to_live_button_->setText (tr ("Return to live activity"));
  return_to_live_button_->setToolButtonStyle (Qt::ToolButtonTextOnly);
  return_to_live_button_->setAutoRaise (false);
  return_to_live_button_->setFocusPolicy (Qt::StrongFocus);
  return_to_live_button_->setCursor (Qt::ArrowCursor);
  return_to_live_button_->setToolTip (tr ("Return to the live activity position"));
  return_to_live_button_->setAccessibleDescription (
      tr ("Live activity is paused while earlier entries are visible."));
  return_to_live_button_->hide ();
  connect (return_to_live_button_, &QToolButton::clicked, this, &DisplayText::scrollToLiveActivity);
  connect (verticalScrollBar (), &QScrollBar::sliderMoved, this, &DisplayText::userScrolledTo);
  connect (verticalScrollBar (), &QScrollBar::actionTriggered, this, [this] (int) {
      userScrolledTo (verticalScrollBar ()->sliderPosition ());
    });
  connect (verticalScrollBar (), &QScrollBar::valueChanged, this, [this] (int) {
      updateReturnToLiveButton ();
    });
  connect (verticalScrollBar (), &QScrollBar::rangeChanged, this, &DisplayText::scrollRangeChanged);
}

void DisplayText::set_configuration (Configuration const * configuration, bool high_volume)
{
  disconnect (vertical_scroll_connection_);
  disconnect (configuration_connection_);
  m_config = configuration;
  high_volume_ = high_volume;
  sticky_scroll_enabled_ = true;
  following_live_activity_ = true;
  live_scroll_position_ = verticalScrollBar ()->value ();
  if (configuration)
    {
      configuration_connection_ = connect (configuration, &Configuration::decodes_from_top_changed,
                                            this, [this] (bool enabled) {
                                              if (high_volume_ && enabled)
                                                {
                                                  following_live_activity_ = true;
                                                }
                                              fitWholeRows ();
                                              updateReturnToLiveButton ();
                                            });
    }
  updateReturnToLiveButton ();
}

void DisplayText::clear ()
{
  if (click_state_ == ClickState::Captured)
    {
      click_state_ = ClickState::Canceled;
    }
  following_live_activity_ = true;
  live_scroll_position_ = 0;
  arrival_timer_.stop ();
  QTextEdit::clear ();
  updateReturnToLiveButton ();
}

void DisplayText::erase ()
{
  clear ();
  Q_EMIT erased ();
}

bool DisplayText::decodesFromTop () const
{
  return high_volume_ && m_config && m_config->decodes_from_top ();
}

bool DisplayText::stickyScrollEnabled () const
{
  return sticky_scroll_enabled_ && !decodesFromTop ();
}

void DisplayText::userScrolledTo (int position)
{
  if (stickyScrollEnabled ())
    {
      following_live_activity_ = position == live_scroll_position_;
      updateReturnToLiveButton ();
    }
}

void DisplayText::scrollRangeChanged (int, int maximum)
{
  if (stickyScrollEnabled ())
    {
      live_scroll_position_ = maximum;
      if (following_live_activity_)
        {
          verticalScrollBar ()->setValue (live_scroll_position_);
        }
    }
  updateReturnToLiveButton ();
}

void DisplayText::scrollToLiveActivity ()
{
  auto * vertical_scroll_bar = verticalScrollBar ();
  live_scroll_position_ = qBound (vertical_scroll_bar->minimum (), live_scroll_position_
                                  , vertical_scroll_bar->maximum ());
  following_live_activity_ = true;
  vertical_scroll_bar->setValue (live_scroll_position_);
  updateReturnToLiveButton ();
}

void DisplayText::updateReturnToLiveButton ()
{
  auto const * vertical_scroll_bar = verticalScrollBar ();
  auto const hint = return_to_live_button_->sizeHint ();
  auto const margin = 3;
  auto const available_width = qMax (0, viewport ()->width () - 2 * margin);
  auto const available_height = qMax (0, viewport ()->height () - 2 * margin);
  auto const button_height = qMin (qMax (hint.height (), qMax (20, vertical_scroll_bar->sizeHint ().width ()))
                                   , available_height);
  auto const button_width = qMin (hint.width () + 8, available_width);
  return_to_live_button_->resize (button_width, button_height);
  return_to_live_button_->move (qMax (margin, viewport ()->width () - button_width - margin)
                                , qMax (margin, viewport ()->height () - button_height - margin));
  auto const wanted = stickyScrollEnabled ()
    && vertical_scroll_bar->maximum () > vertical_scroll_bar->minimum ()
    && !following_live_activity_
    && button_width > 0
    && button_height > 0;
  if (wanted)
    {
      return_to_live_button_->raise ();
    }
  return_to_live_button_->setVisible (wanted);
}

void DisplayText::resizeEvent (QResizeEvent * e)
{
  QTextEdit::resizeEvent (e);
  fitWholeRows ();
  updateReturnToLiveButton ();
}

// The modern looks show whole rows only.  What is left of the height after the last whole row
// stays free under the text: no row is cut at the top while the view follows the live end,
// and none at the bottom at the start of the text.
void DisplayText::fitWholeRows ()
{
  if (fitting_rows_) return;
  auto const margins = viewportMargins ();
  int under = 0;
  if (DubxTheme::modern () && !decodesFromTop ())
    {
      qreal row = 0.;
      auto const first = document ()->firstBlock ();
      auto const second = first.next ();
      if (second.isValid ())
        {
          auto const * layout = document ()->documentLayout ();
          row = layout->blockBoundingRect (second).top () - layout->blockBoundingRect (first).top ();
        }
      if (row < 4.)
        {
          QFontMetricsF const metrics {char_font_ == QFont {} ? font () : char_font_};
          row = metrics.height ();
        }
      auto const inside = viewport ()->height () + margins.bottom ();
      auto const edge = document ()->documentMargin ();
      if (row >= 4. && inside > edge + 2. * row)
        {
          auto const rows = std::floor ((inside - edge) / row);
          under = qBound (0, int (std::floor (inside - edge - rows * row)), int (std::ceil (row)));
        }
      if (row >= 4.) verticalScrollBar ()->setSingleStep (qMax (1, qRound (row)));
    }
  if (under != margins.bottom ())
    {
      QScopedValueRollback<bool> guard {fitting_rows_, true};
      setViewportMargins (margins.left (), margins.top (), margins.right (), under);
    }
}

void DisplayText::setContentFont(QFont const& font)
{
  auto const preserve_view = stickyScrollEnabled () && !following_live_activity_;
  QTextCursor view_anchor;
  int anchor_offset {0};
  if (preserve_view)
    {
      view_anchor = cursorForPosition (QPoint {1, 1});
      anchor_offset = cursorRect (view_anchor).top ();
    }

  char_font_ = font;
  QTextCursor cursor {document ()};
  cursor.select (QTextCursor::Document);
  cursor.beginEditBlock ();
  // the modern looks merge the font alone: the format of the last character carries the
  // colours of its own row (and a highlighted callsign its chip), which are not for all rows
  auto char_format = DubxTheme::modern () ? QTextCharFormat {} : cursor.charFormat ();
  char_format.setFont (char_font_);
  cursor.mergeCharFormat (char_format);
  cursor.clearSelection ();
  cursor.movePosition (QTextCursor::End);

  // position so viewport scrolled to left
  cursor.movePosition (QTextCursor::Up);
  cursor.movePosition (QTextCursor::StartOfLine);
  cursor.endEditBlock ();
  fitWholeRows ();              // the rows have another height now

  auto * vertical_scroll_bar = verticalScrollBar ();
  if (!stickyScrollEnabled () || following_live_activity_)
    {
      if (!decodesFromTop ())
        {
          setTextCursor (cursor);
          ensureCursorVisible ();
        }
      if (stickyScrollEnabled ())
        {
          live_scroll_position_ = vertical_scroll_bar->value ();
        }
    }
  else
    {
      vertical_scroll_bar->setValue (vertical_scroll_bar->value ()
                                     + cursorRect (view_anchor).top () - anchor_offset);
      if (!decodesFromTop ())
        {
          live_scroll_position_ = vertical_scroll_bar->maximum ();
        }
    }
  updateReturnToLiveButton ();
}

void DisplayText::captureClick (QMouseEvent const * event)
{
  auto cursor = cursorForPosition (event->pos ());
  pressed_line_ = cursor.block ().text ();
  auto const click_position = cursor.position () - cursor.block ().position ();
  cursor.select (QTextCursor::WordUnderCursor);
  pressed_word_ = cursor.selectedText ();
  auto token_start = click_position;
  auto token_end = click_position;
  while (token_start > 0 && !pressed_line_.at (token_start - 1).isSpace ())
    {
      --token_start;
    }
  while (token_end < pressed_line_.size () && !pressed_line_.at (token_end).isSpace ())
    {
      ++token_end;
    }
  pressed_token_ = pressed_line_.mid (token_start, token_end - token_start);
  pressed_button_ = event->button ();
  click_state_ = ClickState::Captured;
}

void DisplayText::mousePressEvent (QMouseEvent * event)
{
  captureClick (event);
  QTextEdit::mousePressEvent (event);
}

void DisplayText::mouseDoubleClickEvent (QMouseEvent * event)
{
  if (click_state_ == ClickState::Canceled)
    {
      pressed_button_ = Qt::NoButton;
      click_state_ = ClickState::None;
      return;
    }

  if (click_state_ == ClickState::None || pressed_button_ != event->button ())
    {
      captureClick (event);
    }

  auto const line = pressed_line_;
  auto const word = pressed_word_;
  pressed_button_ = Qt::NoButton;
  click_state_ = ClickState::None;
  auto const token = pressed_token_;
  Q_EMIT selectCallsign (line, word, event->modifiers (), token);
}

void DisplayText::insertLineSpacer(QString const& line)
{
  insertText (line, "#d3d3d3");
}

namespace
{
  using Highlight = DecodeHighlightingModel::Highlight;
  using highlight_types = DecodeHighlightingModel::HighlightTypes;
  Highlight set_colours (Configuration const * config, QColor * bg, QColor * fg, highlight_types const& types)
  {
    if (config)
      {
        auto const resolved = DecodeHighlightingModel::resolve_colors (
          config->decode_highlighting ().items (), types, *bg, *fg);
        *bg = resolved.background_;
        *fg = resolved.foreground_;
        return resolved.type_;
      }
    return Highlight::CQ;
  }
}

void DisplayText::insertText(QString const& text, QColor bg, QColor fg
                             , QString const& call1, QString const& call2, QTextCursor::MoveOperation location)
{
  auto const kind = static_cast<RowKind> (row_kind_);
  auto const key_token = row_key_token_;
  row_kind_ = static_cast<int> (RowKind::Plain);
  row_key_token_.clear ();
  auto const look = DubxTheme::look ();
  bool const modern = DubxTheme::modern ();
  if (styled_look_ != static_cast<int> (look)) restyle ();

  auto const preserve_view = stickyScrollEnabled () && !following_live_activity_;
  QTextCursor view_anchor;
  int anchor_offset {0};
  if (preserve_view)
    {
      view_anchor = cursorForPosition (QPoint {1, 1});
      anchor_offset = cursorRect (view_anchor).top ();
    }

  auto cursor = textCursor ();
  cursor.movePosition (location);
  auto block_format = cursor.blockFormat ();
  auto format = cursor.blockCharFormat ();
  format.setFont (char_font_);
  format.clearBackground ();
  block_format.clearBackground ();
  format.clearForeground ();
  DubxHighlight::RowStyle style;
  if (modern)
    {
      // the modern looks: the row's ground, edge and chips are drawn by paintEvent from the
      // colours as configured; the text gets a colour that reads on that ground
      style = DubxHighlight::rowStyle (bg, fg, kind, look);
      if (style.text.isValid ())
        {
          format.setForeground (style.text);
        }
    }
  else
    {
      if (bg.isValid ())
        {
          block_format.setBackground (bg);
        }
      if (fg.isValid ())
        {
          format.setForeground (fg);
        }
      else if (bg.isValid () && bg.alpha () > 0)
        {
          // a highlight colour without a text colour (Settings > Colors): the look's own text
          // colour may be as light as the highlight, so take black or white, whichever reads
          // on that background
          format.setForeground (classic_text_on (bg));
        }
    }
  // the word the row is about gets a chip: "CQ" in a CQ, my own call in a call to me
  int chip_length {0};
  int chip_start {-1};
  if (kind == RowKind::CQ)
    {
      chip_start = find_key_token (text, {QStringLiteral ("CQ"), QStringLiteral ("QRZ")}, &chip_length);
    }
  else if (kind == RowKind::MyCall)
    {
      chip_start = find_key_token (text, {key_token}, &chip_length);
    }
  set_colour_property (block_format, SourceBackground, bg);
  set_colour_property (block_format, SourceForeground, fg);
  block_format.clearProperty (SourceKind);
  block_format.clearProperty (ChipStart);
  block_format.clearProperty (ChipLength);
  if (kind != RowKind::Plain)
    {
      block_format.setProperty (SourceKind, static_cast<int> (kind));
    }
  if (chip_start >= 0)
    {
      block_format.setProperty (ChipStart, chip_start);
      block_format.setProperty (ChipLength, chip_length);
    }
  format.clearProperty (TokenBackground);
  format.clearProperty (TokenForeground);
  if (cursor.position ())
    {
      cursor.insertBlock (block_format, format);
    }
  else
    {
      cursor.setBlockFormat (block_format);
      cursor.setBlockCharFormat (format);
    }
  auto const row_position = cursor.position ();

  // a callsign highlighted on its own (highlight_callsign): its colours over the row's
  auto const highlight_token = [&] (QTextCharFormat& token_format, QPair<QColor, QColor> const& colours) {
    if (modern)
      {
        auto const token = DubxHighlight::tokenStyle (colours.first, colours.second, style, look);
        if (token.text.isValid ())
          {
            token_format.setForeground (token.text);
          }
      }
    else
      {
        if (colours.first.isValid ())
          {
            token_format.setBackground (colours.first);
          }
        if (colours.second.isValid ())
          {
            token_format.setForeground (colours.second);
          }
      }
    set_colour_property (token_format, TokenBackground, colours.first);
    set_colour_property (token_format, TokenForeground, colours.second);
  };

  int text_index {0};
  auto temp_format = format;
  if (call1.size ())
    {
      auto call_index = text.indexOf (call1);
      if (call_index != -1) // sanity check
        {
          auto pos = highlighted_calls_.find (call1);
          if (pos != highlighted_calls_.end ())
            {
              cursor.insertText(text.left (call_index));
              highlight_token (temp_format, pos.value ());
              cursor.insertText(text.mid (call_index, call1.size ()), temp_format);
              text_index = call_index + call1.size ();
            }
        }
    }
  if (call2.size ())
    {
      auto call_index = text.indexOf (call2, text_index);
      if (call_index != -1) // sanity check
        {
          auto pos = highlighted_calls_.find (call2);
          if (pos != highlighted_calls_.end ())
            {
              temp_format = format;
              cursor.insertText(text.mid (text_index, call_index - text_index), format);
              highlight_token (temp_format, pos.value ());
              cursor.insertText(text.mid (call_index, call2.size ()), temp_format);
              text_index = call_index + call2.size ();
            }
        }
    }
  cursor.insertText(text.mid (text_index), format);

  if (modern)
    {
      auto row = document ()->findBlock (row_position);
      if (chip_start >= 0 && style.chipText.isValid ())
        {
          // the key token lies on a chip of its own: only its colour changes, never the text
          QTextCursor chip {row};
          chip.setPosition (row.position () + chip_start);
          chip.setPosition (row.position () + chip_start + chip_length, QTextCursor::KeepAnchor);
          QTextCharFormat chip_format;
          chip_format.setForeground (style.chipText);
          chip.mergeCharFormat (chip_format);
        }
      startArrival (row, DubxHighlight::arrivalDuration (style));
    }

  if (document ()->blockCount () <= 3) fitWholeRows ();  // the height of a row is known now

  // position so viewport scrolled to left
  cursor.movePosition (QTextCursor::StartOfLine);
  if ((!stickyScrollEnabled () || following_live_activity_) && !decodesFromTop ())
    {
      setTextCursor (cursor);
      ensureCursorVisible ();
    }
  document ()->setMaximumBlockCount (document ()->maximumBlockCount ());
  auto * vertical_scroll_bar = verticalScrollBar ();
  if (preserve_view)
    {
      vertical_scroll_bar->setValue (vertical_scroll_bar->value ()
                                     + cursorRect (view_anchor).top () - anchor_offset);
    }
  if (stickyScrollEnabled ())
    {
      live_scroll_position_ = vertical_scroll_bar->maximum ();
    }
  updateReturnToLiveButton ();
}

void DisplayText::extend_vertical_scrollbar (int min, int max)
{
  if (high_volume_ && m_config && m_config->decodes_from_top ())
    {
      if (max && max != modified_vertical_scrollbar_max_)
        {
          setViewportMargins (0,4,0,0);  // ensure first line is readable
          auto vp_margins = viewportMargins ();
          // add enough to vertical scroll bar range to allow last
          // decode to just scroll of the top of the view port
          max += viewport ()->height () - vp_margins.top () - vp_margins.bottom ();
          modified_vertical_scrollbar_max_ = max;
        }
      verticalScrollBar ()->setRange (min, max);
    }
}

void DisplayText::new_period ()
{
  auto const preserve_view = stickyScrollEnabled () && !following_live_activity_;
  QTextCursor view_anchor;
  int anchor_offset {0};
  if (preserve_view)
    {
      view_anchor = cursorForPosition (QPoint {0, 0});
      anchor_offset = cursorRect (view_anchor).top ();
    }

  if (m_config->decodes_from_top ()) {
    document ()->setMaximumBlockCount (4800);
    document ()->setMaximumBlockCount (5000);
  }
  alertsTimer.stop ();
  disconnect (&alertsTimer, &QTimer::timeout, this, &DisplayText::AudioAlerts);
  if (m_config->alert_Enabled() && (m_config->alert_MyCall() || m_config->alert_DXCC() || m_config->alert_DXCCOB() ||
      m_config->alert_Grid() || m_config->alert_GridOB() || m_config->alert_Continent() || m_config->alert_ContinentOB() ||
      m_config->alert_CQZ() || m_config->alert_CQZOB() || m_config->alert_ITUZ() || m_config->alert_ITUZOB() ||
      m_config->alert_CQ())) {
      connect (&alertsTimer, &QTimer::timeout, this, &DisplayText::AudioAlerts);
      alertsTimer.setSingleShot (true);
      alertsTimer.start (1000);
  }

  extend_vertical_scrollbar (verticalScrollBar ()->minimum (), verticalScrollBar ()->maximum ());
  if (high_volume_ && m_config && m_config->decodes_from_top () && !vertical_scroll_connection_)
    {
      vertical_scroll_connection_ = connect (verticalScrollBar (), &QScrollBar::rangeChanged
                                             , [this] (int min, int max) {
                                               extend_vertical_scrollbar (min, max );
                                             });
    }
  auto * vertical_scroll_bar = verticalScrollBar ();
  if (stickyScrollEnabled ())
    {
      live_scroll_position_ = vertical_scroll_bar->maximum ();
    }
  if (!stickyScrollEnabled () || following_live_activity_)
    {
      vertical_scroll_bar->setSliderPosition (vertical_scroll_bar->maximum ());
      if (stickyScrollEnabled ())
        {
          live_scroll_position_ = vertical_scroll_bar->value ();
        }
    }
  else
    {
      vertical_scroll_bar->setValue (vertical_scroll_bar->value ()
                                     + cursorRect (view_anchor).top () - anchor_offset);
    }
  updateReturnToLiveButton ();
}

QString DisplayText::appendWorkedB4 (QString message, DecodeClassification const& classification,
                                     QColor * bg, QColor * fg,
                                     QString extra, QString const& state, bool entityMismatch)
{
  auto const entity_view = m_config->include_WAE_entities () ? AD1CCty::EntityView::WAE : AD1CCty::EntityView::DXCC;
  if (!classification.worked || !classification.entity) return message;
  auto const& looked_up = *classification.entity;
  if (classification.workedOnBand && classification.workedOnBand->call) m_points = 0;
  message = message.trimmed ();
  auto const& types = classification.highlights;
  auto alert = [&] (Highlight type, bool enabled, bool& pending) {
    if (!muted && enabled && std::find (types.begin (), types.end (), type) != types.end ()) pending = true;
  };
  alert (Highlight::DXCC, m_config->alert_DXCC (), play_DXCC);
  alert (Highlight::DXCCBand, m_config->alert_DXCCOB (), play_DXCCOB);
  alert (Highlight::Grid, m_config->alert_Grid (), play_Grid);
  alert (Highlight::GridBand, m_config->alert_GridOB (), play_GridOB);
  alert (Highlight::Continent, m_config->alert_Continent (), play_Continent);
  alert (Highlight::ContinentBand, m_config->alert_ContinentOB (), play_ContinentOB);
  alert (Highlight::CQZone, m_config->alert_CQZ (), play_CQZ);
  alert (Highlight::CQZoneBand, m_config->alert_CQZOB (), play_CQZOB);
  alert (Highlight::ITUZone, m_config->alert_ITUZ (), play_ITUZ);
  alert (Highlight::ITUZoneBand, m_config->alert_ITUZOB (), play_ITUZOB);
  auto top_highlight = set_colours (m_config, bg, fg, types);

  switch (top_highlight)
    {
    case Highlight::Continent:
    case Highlight::ContinentBand:
      extra += AD1CCty::continent (looked_up.continent);
      break;
    case Highlight::CQZone:
    case Highlight::CQZoneBand:
      extra += QString {"CQ Zone %1"}.arg (looked_up.CQ_zone);
      break;
    case Highlight::ITUZone:
    case Highlight::ITUZoneBand:
      extra += QString {"ITU Zone %1"}.arg (looked_up.ITU_zone);
      break;
    default:
      if (m_bPrincipalPrefix)
        {
          extra += looked_up.identity (entity_view).primary_prefix;
        }
      else if (!state.isEmpty () || entityMismatch)
        {
          // A grid-derived U.S. state overrides the callsign's own DXCC
          // entity name here: KL7YY operating from DM78 should be shown
          // with "U.S.A." (matching the state that follows when GridMap()
          // is on), not "Alaska" -- the entity his callsign happens to be
          // licensed under, not where he's actually transmitting from.
          // entityMismatch catches this even with GridMap() off (no state
          // code follows, but the entity name itself still shouldn't lie);
          // state alone catches it whenever GridMap() is on, including the
          // case where the call genuinely is in its home entity (KL7UW
          // really in Alaska still reads "U.S.A. AK", not "Alaska AK").
          // Worked-before/DXCC credit above is unaffected; this only
          // changes what's shown.
          extra += "U.S.A.";
        }
      else
        {
          extra += looked_up.display_name (entity_view);
        }
    }

    if(((m_points == 00) or (m_points == -1)) and m_bDisplayPoints) return message;
    return leftJustifyAppendage (message, extra);
}

QString DisplayText::leftJustifyAppendage (QString message, QString const& appendage0) const
{
  QString appendage=appendage0;
  if(m_bDisplayPoints and (m_points>0)) {
    appendage=" " + QString::number(m_points);
    if(m_points<10) appendage=" " + appendage;
  }
  if (appendage.size ())
    {
      // allow for seconds
      int padding {message.indexOf (" ") > 4 ? 2 : 0};

      // use a nbsp to save the start of appended text so we can find
      // it again later, align appended data at a fixed column if
      // there is space otherwise let it float to the right
      int space_count;
      space_count = (40 + m_config->align_steps() + padding - message.size ());
      if (space_count > 0) {
        message += QString {space_count, QChar {' '}};
      }
      message += QChar::Nbsp + appendage;
    }
  return message;
}

bool DisplayText::displayDecodedText(DecodedText const& decodedText, QString const& myCall,
                                     QString const& mode,
                                     bool displayDXCCEntity, LogBook const& logBook,
                                     QString const& currentBand, bool ppfx, bool bCQonly,
                                     bool haveFSpread, float fSpread, bool bDisplayPoints,
                                     int points, QString distance, bool alertsMuted,
                                     DecodeClassification const * classification)
{
  auto const ownClassification = classification ? DecodeClassification {}
    : classifyDecode (decodedText, mode, currentBand, logBook, &m_config->lotw_users ());
  auto const& facts = classification ? *classification : ownClassification;
  auto const entity_view = m_config->include_WAE_entities () ? AD1CCty::EntityView::WAE : AD1CCty::EntityView::DXCC;
  m_points=points;
  m_bDisplayPoints=bDisplayPoints;
  m_bPrincipalPrefix=ppfx;
  muted=alertsMuted;
  QColor bg;
  QColor fg;
  auto row_kind = RowKind::Plain;
  auto const& fields = decodedText.fields ();
  auto const& words = decodedText.payloadWords ();
  bool const is_73 = words.contains ("73") || words.contains ("RR73")
    || !fields.acknowledgedRecipient.isEmpty ();
  if (fields.cq) {
    if (m_config->alert_CQ()) {
      if (!muted) play_CQ = true;
    }
  }
  bool const CQcall = fields.cq || fields.destination == "QRZ"
    || (is_73 && m_config->highlight_73 ());
  if (!CQcall && bCQonly) return false;
  auto message = decodedText.string();
  auto const& dxCall = facts.sender;
  auto const& dxGrid = facts.grid;
  message = message.left (message.indexOf (QChar::Nbsp)).trimmed (); // strip appended info
  QString extra;
  QString state;    // NJ0A -- populated only when GridMap() is enabled; drives
                     // both the entity-name override below and the trailing
                     // state code appended at the end of this function.

  // K (contiguous US), KL (Alaska), KH6 (Hawaii), KH0 (Mariana Is.),
  // KH2 (Guam), KH8 (American Samoa), KP2 (US Virgin Is.), KP4 (Puerto
  // Rico), and KG4 (Guantanamo Bay) are all separate DXCC entities that
  // license under the same K/N/W/A callsign blocks (e.g. a WP3 call
  // resolves to the KP4 entity via lookup() below, same as KP4 itself).
  // cty.dat already exact-matches ordinary stateside KG4-suffix calls back
  // to primary_prefix "K", so primary_prefix "KG4" here only ever means a
  // genuine Guantanamo Bay call. Any of these can genuinely be transmitting
  // from one of the 50 states (e.g. KL7YY portable from Colorado, or KP4
  // portable from Nebraska), so all are eligible for grid-based state
  // mapping, not just plain "K" calls. The remaining K/N/W/A-administered
  // entities (Baker & Howland, Palmyra & Jarvis, Wake, Navassa, Desecheo,
  // Swains, plus the deleted Johnston and Midway) are intentionally
  // omitted: they have no resident ham population, so they're never
  // genuinely "home" to a callsign the way the entities above are --
  // activations are DXpeditions using calls issued for the trip.
  static QStringList const us_family_prefixes {
    "K", "KL", "KH6", "KH0", "KH2", "KH8", "KP2", "KP4", "KG4"};
  // KL and KH6 are the only entities in that set with their own recognized
  // "state" code in grid.dat (Alaska and Hawaii are modelled there like
  // states). If a KL/KH6 call's grid resolves to exactly that code, the
  // call really is where its callsign says -- no entity-name mismatch, even
  // with GridMap() off. The other entities (KH0/KH2/KH8/KP2/KP4) have no
  // such code, since their home territories aren't in grid.dat at all,
  // so any resolved state for one of those always indicates the operator
  // is actually transmitting from the mainland.
  static QHash<QString, QString> const home_state_for_entity {
    {"KL", "AK"}, {"KH6", "HI"}};
  auto const dxRecord = facts.entity.value_or (AD1CCty::Record {});
  bool const usFamilyEntity = us_family_prefixes.contains (dxRecord.dxcc.primary_prefix);

  // entityMismatch answers "does this call's grid contradict its own DXCC
  // entity" independently of GridMap()/GridMapAll(), so the entity-name
  // choice below can be corrected (KL7YY operating from DM78 should not be
  // labelled "Alaska") even when the operator hasn't enabled the separate
  // "show the state code too" feature that state/GridMap() controls.
  QString rawState;
  bool entityMismatch = false;
  if (dxGrid.length() > 0 && usFamilyEntity) {
      rawState = logBook.countries ()->findState (dxGrid);
      if (rawState == "**") rawState.clear ();
      entityMismatch = !rawState.isEmpty ()
        && rawState != home_state_for_entity.value (dxRecord.dxcc.primary_prefix);
  }
  if (dxGrid.length() > 0 && usFamilyEntity && m_config->GridMap()) {
      if (CQcall || is_73 || m_config->GridMapAll()) {
        state = rawState;
      }
  }
  //NJ0A

  if (haveFSpread)
    {
      extra += QString {"%1"}.arg (fSpread, 5, 'f', fSpread < 0.95 ? 3 : 2) + QChar {' '};
    }
  auto const& annotations = decodedText.annotations ();
  if (!annotations.suffix.isEmpty () && (annotations.ap || annotations.q >= 0)
      && message.endsWith (annotations.suffix))
    {
      extra += annotations.suffix + QChar {' '};
      message.chop (annotations.suffix.size ());
      message = message.trimmed ();
    }
  if (CQcall || (is_73 && m_config->highlight_73()) || (mode == "FT4" && m_config->highlight_73() && m_config->NCCC_Sprint()
      && (SpecOp::NA_VHF == m_config->special_op_id()) && fields.exchange == "R"))
    {
      row_kind = RowKind::CQ;
      if (displayDXCCEntity)
        {
          // if enabled add the DXCC entity and B4 status to the end of the
          // preformated text line t1
          message = appendWorkedB4 (message, facts, &bg, &fg, extra, state, entityMismatch);
        }
      else
        {
          message = leftJustifyAppendage (message, extra);
          highlight_types types {Highlight::CQ};
          if (std::find (facts.highlights.begin (), facts.highlights.end (), Highlight::LotW)
              != facts.highlights.end ())
            {
              types.push_back (Highlight::LotW);
            }
          set_colours (m_config, &bg, &fg, types);
        }
    }
  else
    {
      if (m_config->show_country_names())
        {
          auto const& looked_up = dxRecord;
          if (m_bPrincipalPrefix) {
              extra += looked_up.identity (entity_view).primary_prefix;
          } else if (!state.isEmpty () || entityMismatch) {
              // Same reasoning as the CQ-line case above: a grid-derived
              // U.S. state overrides the callsign's own DXCC entity name.
              extra += "U.S.A.";
          } else {
              extra += looked_up.display_name (entity_view);
          }
          message = leftJustifyAppendage(message, extra);
        }
      else
        {
          message = leftJustifyAppendage (message, extra);
        }
    }

  if (!myCall.isEmpty () && !fields.hasMalformedCalls)
    {
      auto const baseCall = Radio::base_callsign (myCall);
      auto const matchesOwnCall = [&myCall, &baseCall] (QString const& call) {
        return call == myCall || call == baseCall;
      };
      if (matchesOwnCall (fields.destination) || matchesOwnCall (fields.acknowledgedRecipient))
        {
          highlight_types types {Highlight::MyCall};
          set_colours (m_config, &bg, &fg, types);
          row_kind = RowKind::MyCall;
          row_key_token_ = matchesOwnCall (fields.destination) ? fields.destination : fields.acknowledgedRecipient;
          if (m_config->alert_MyCall()) play_MyCall = true;
        }
      else if (matchesOwnCall (fields.sender))
        {
          highlight_types types {Highlight::Tx};
          set_colours (m_config, &bg, &fg, types);
          row_kind = RowKind::Tx;
        }
    }

  if (m_config->GridMap() && !m_bDisplayPoints) {
      if (ppfx) {               //NJ0A
          extra = " ";
      } else {
          extra = "      ";
      }
      message = leftJustifyAppendage(message, state);    //NJ0A
  }

  // display distance and azimuth
  if (distance.length() > 0) {
      if (m_config->align()) {
          if (!displayDXCCEntity) {
              message = leftJustifyAppendage (message, "[" + distance + "]");
          } else {
              QString space = " ";
              if (m_bPrincipalPrefix) {
                  if (message.length() < (49 + m_config->align_steps() + m_config->align_steps2())) {
                      message = leftJustifyAppendage ((message + (space.repeated(30))).left(48 + m_config->align_steps() + m_config->align_steps2()), "[" + distance + "]");
                  } else {
                      message = leftJustifyAppendage (message, " [" + distance + "]");
                  }
              } else {
                  if (message.length() < 59 + m_config->align_steps() + m_config->align_steps2()) {
                      message = leftJustifyAppendage ((message + (space.repeated(40))).left(59 + m_config->align_steps() + m_config->align_steps2()), "[" + distance + "]");
                  } else {
                      message = leftJustifyAppendage (message, "[" + distance + "]");
                  }
              }
          }
      } else {
         message = leftJustifyAppendage (message, "[" + distance + "]");
      }
  }

  // initialize audible alerts for MSK144 (still experimental)
  if(mode=="MSK144") {
    if ((m_config->alert_Enabled()) && ((m_config->alert_DXCC()) || (m_config->alert_DXCCOB()) || (m_config->alert_Grid()) ||
        (m_config->alert_GridOB()) || (m_config->alert_Continent()) || (m_config->alert_ContinentOB()) || (m_config->alert_CQZ()) ||
        (m_config->alert_CQZOB()) || (m_config->alert_ITUZ()) || (m_config->alert_ITUZOB()) || (m_config->alert_CQ()))) {
      alertsTimer.stop ();
      disconnect (&alertsTimer, &QTimer::timeout, this, &DisplayText::AudioAlerts);
      connect (&alertsTimer, &QTimer::timeout, this, &DisplayText::AudioAlerts);
      alertsTimer.setSingleShot (true);
      alertsTimer.start (1000);
    }
  }

  row_kind_ = static_cast<int> (row_kind);
  insertText (message.trimmed (), bg, fg, decodedText.call (), dxCall);
  return true;
}

void DisplayText::displayTransmittedText(QString text, QString modeTx, qint32 txFreq,
                                         bool bFastMode, double TRperiod,bool bSuperfox)
{
    QString t1=" @  ";
    if(modeTx=="FT4") t1=" +  ";
    if(modeTx=="FT2") t1=" *  ";
    if(modeTx.contains("FT8")) t1=" ~  ";
    if(modeTx=="JT4") t1=" $  ";
    if(modeTx=="Q65") t1=" :  ";
    if(modeTx=="DUB") t1=" %  ";
    if(modeTx=="JT65") t1=" #  ";
    if(modeTx=="MSK144") t1=" &  ";
    if(modeTx=="FST4") t1=" `  ";
    QString t2;
    t2 = t2.asprintf("%4d",txFreq);
    QString t;
    if(bFastMode or modeTx=="FT8" or (modeTx=="FT4" || modeTx=="FT2") or (TRperiod<60) or
       ((modeTx=="Q65" or modeTx=="DUB") and TRperiod==60)) {
      t = QDateTime::currentDateTimeUtc().toString("hhmmss") + \
        "  Tx      " + t2 + t1 + text;
    } else if(modeTx.mid(0,6)=="FT8fox") {
      t = QDateTime::currentDateTimeUtc().toString("hhmmss") + \
        " Tx" + modeTx.mid(7) + " " + text;
    } else {
      t = QDateTime::currentDateTimeUtc().toString("hhmm") + \
        "  Tx      " + t2 + t1 + text;
    }
    QColor bg;
    QColor fg;
    highlight_types types {Highlight::Tx};
    set_colours (m_config, &bg, &fg, types);
    if(bSuperfox and t.contains(";")) {
      int i0=t.indexOf(";");
      int i1=t.indexOf("<");
      int i2=t.indexOf(">");
      QString foxcall=t.mid(i1+1,i2-i1-1);
      t2=t.left(i0).replace(" RR73", " " + foxcall + " RR73");
      QString t3=t.left(24) + t.mid(i0+2,-1).remove("<").remove(">");
      row_kind_ = static_cast<int> (RowKind::Tx);
      insertText (t2, bg, fg);
      row_kind_ = static_cast<int> (RowKind::Tx);
      insertText (t3, bg, fg);
    } else {
      row_kind_ = static_cast<int> (RowKind::Tx);
      insertText (t, bg, fg);
    }
}

void DisplayText::displayQSY(QString text)
{
  QString t = QDateTime::currentDateTimeUtc().toString("hhmmss") + "            " + text;
  insertText (t, "hotpink");
}

void DisplayText::displayHoundToBeCalled(QString t, bool bAtTop, QColor bg, QColor fg)
{
  if (bAtTop)  t = t + "\n"; // need a newline when insertion at top
  insertText(t, bg, fg, "", "", bAtTop ? QTextCursor::Start : QTextCursor::End);
}

void DisplayText::setHighlightedHoundText(QString t) {
  QColor bg=QColor{255,255,255};
  QColor fg=QColor{0,0,0};
  highlight_types types{Highlight::Call};
  set_colours(m_config, &bg, &fg, types);
  // t is multiple lines of text, each line is a hound calling
  // iterate through each line and highlight the callsign
  auto lines = t.split(QChar('\n'), SkipEmptyParts);
  clear();
  foreach (auto line, lines)
  {
    auto fields = line.split(QChar(' '), SkipEmptyParts);
    insertText(line, bg, fg, fields.first(), QString{});
  }
}

namespace
{
  void update_selection (QTextCursor& cursor, QColor const& bg, QColor const& fg)
  {
    QTextCharFormat format {cursor.charFormat ()};
    if (DubxTheme::modern ())
      {
        // the token's ground is a chip drawn by paintEvent; the text takes the colour that
        // reads on it.  The colours as asked for stay with the characters.
        auto const look = DubxTheme::look ();
        auto const token = DubxHighlight::tokenStyle (bg, fg, row_style (cursor.block ().blockFormat (), look), look);
        format.clearBackground ();
        if (token.text.isValid ())
          {
            format.setForeground (token.text);
          }
        set_colour_property (format, TokenBackground, bg);
        set_colour_property (format, TokenForeground, fg);
        cursor.setCharFormat (format);
        return;
      }
    if (bg.isValid ())
      {
        format.setBackground (bg);
      }
    else
      {
        format.clearBackground ();
      }
    if (fg.isValid ())
      {
        format.setForeground (fg);
      }
    else
      {
        format.clearForeground ();
      }
    set_colour_property (format, TokenBackground, bg);
    set_colour_property (format, TokenForeground, fg);
    cursor.mergeCharFormat (format);
  }

  void reset_selection (QTextCursor& cursor)
  {
    // restore previous text format, we rely on the text
    // char format at he start of the selection being the
    // old one which should be the case
    auto c2 = cursor;
    c2.setPosition (c2.selectionStart ());
    cursor.setCharFormat (c2.charFormat ());
  }
}

namespace
{
  QString get_timestamp (QTextCursor& cursor)
  {
    QString timestamp;
    if (cursor.movePosition (QTextCursor::PreviousCharacter)
        && cursor.movePosition (QTextCursor::StartOfLine)
        && cursor.movePosition (QTextCursor::EndOfWord, QTextCursor::KeepAnchor)
        && cursor.hasSelection ())
      {
        timestamp = cursor.selectedText ();
        cursor.movePosition (QTextCursor::StartOfLine);
      }
    return timestamp;
  }
}

namespace
{
  bool is_callsign_text (QString const& text)
  {
    if (text.isEmpty () || text.size () > 32)
      {
        return false;
      }
    return std::all_of (text.cbegin (), text.cend (), [] (QChar c) {
      return (c >= QChar {'A'} && c <= QChar {'Z'})
          || (c >= QChar {'a'} && c <= QChar {'z'})
          || (c >= QChar {'0'} && c <= QChar {'9'})
          || c == QChar {'/'}
          || c == QChar {'<'}
          || c == QChar {'>'};
    });
  }

  QTextCursor find_callsign (QTextDocument const& document, QString const& callsign, QTextCursor cursor)
  {
    auto const continues_callsign = [] (QChar c) {
      return c.isLetterOrNumber () || c == QLatin1Char {'/'};
    };
    while (!(cursor = document.find (callsign, cursor)).isNull ())
      {
        auto start = cursor.selectionStart ();
        auto end = cursor.selectionEnd ();
        auto before = document.characterAt (start - 1);
        auto after = document.characterAt (end);
        if (before == QLatin1Char {'<'})
          {
            --start;
            before = document.characterAt (start - 1);
          }
        if (after == QLatin1Char {'>'})
          {
            ++end;
            after = document.characterAt (end);
          }
        if (continues_callsign (before) || continues_callsign (after))
          {
            continue;
          }
        if (start != cursor.selectionStart () || end != cursor.selectionEnd ())
          {
            cursor.setPosition (start);
            cursor.setPosition (end, QTextCursor::KeepAnchor);
          }
        return cursor;
      }
    return cursor;
  }

  int constexpr max_highlighted_calls {5000};
}

void DisplayText::highlight_callsign (QString const& callsign, QColor const& bg,
                                      QColor const& fg, bool last_period_only)
{
  if (callsign == "CLEARALL!")
    {
      highlighted_calls_.clear ();
      return;
    }
  if (callsign == "0" || !is_callsign_text (callsign))
    {
      return;
    }

  bool const apply_highlight {bg.isValid () || fg.isValid ()};
  if (!last_period_only)
    {
      auto const key = callsign.toUpper ();
      if (apply_highlight)
        {
          if (highlighted_calls_.size () >= max_highlighted_calls && !highlighted_calls_.contains (key))
            {
              return;
            }
          highlighted_calls_.insert (key, qMakePair (bg, fg));
        }
      else
        {
          highlighted_calls_.remove (key);
        }
    }

  QTextCharFormat old_format {currentCharFormat ()};
  QTextCursor cursor {document ()};
  if (last_period_only)
    {
      cursor.movePosition (QTextCursor::End);
      QTextCursor period_start {cursor};
      QTextCursor prior {cursor};
      auto period_timestamp = get_timestamp (period_start);
      while (period_timestamp.size () && period_timestamp == get_timestamp (prior))
        {
          period_start = prior;
        }
      cursor = period_start;
    }
  while (!(cursor = find_callsign (*document (), callsign, cursor)).isNull ())
    {
      if (apply_highlight)
        {
          update_selection (cursor, bg, fg);
        }
      else
        {
          reset_selection (cursor);
        }
    }
  setCurrentCharFormat (old_format);
}

//
// The modern looks.  The document holds the text and its colours only; each row's ground, its
// accent edge and the chips behind key tokens are drawn here, under the text, from the colours
// as configured (kept in the row's format), and a row that has just come in is drawn with a
// short arrival on top.  Nothing here changes the text, so selection, copy and the double
// click work on exactly what the classic look shows.
//
namespace
{
  // the rows that show in a part of the viewport: f (block, its rectangle in the viewport)
  template<typename F>
  void for_visible_rows (DisplayText const& display, QRect const& clip, F f)
  {
    auto const * layout = display.document ()->documentLayout ();
    QPointF const offset {-qreal (display.horizontalScrollBar ()->value ()),
                          -qreal (display.verticalScrollBar ()->value ())};
    auto const width = display.viewport ()->width ();
    for (auto block = display.cursorForPosition (QPoint {0, qMax (0, clip.top ())}).block ();
         block.isValid (); block = block.next ())
      {
        auto const bounds = layout->blockBoundingRect (block).translated (offset);
        if (bounds.top () > clip.bottom ()) break;
        if (bounds.bottom () < clip.top () || bounds.height () <= 0.) continue;
        f (block, QRectF {0., bounds.top (), qreal (width), bounds.height ()}, offset);
      }
  }

  bool is_styled (QTextBlockFormat const& format)
  {
    return format.hasProperty (SourceBackground) || format.hasProperty (SourceForeground)
      || format.hasProperty (SourceKind);
  }
}

void DisplayText::paintEvent (QPaintEvent * event)
{
  if (!DubxTheme::modern ())
    {
      QTextEdit::paintEvent (event);    // the classic look: nothing of this
      return;
    }
  auto const look = DubxTheme::look ();
  {
    QPainter p {viewport ()};
    p.setClipRegion (event->region ());
    for_visible_rows (*this, event->rect (), [&] (QTextBlock const& block, QRectF const& row, QPointF const& offset) {
        auto const block_format = block.blockFormat ();
        auto const style = row_style (block_format, look);
        DubxHighlight::paintRow (p, row, style);
        auto const * text_layout = block.layout ();
        if (!text_layout || text_layout->lineCount () < 1) return;
        auto const line = text_layout->lineAt (0);
        auto const origin = text_layout->position () + offset;
        auto const token_rect = [&] (int start, int length) {
          auto const x0 = line.cursorToX (start);
          auto const x1 = line.cursorToX (start + length);
          return QRectF {origin.x () + x0, origin.y () + line.y (), x1 - x0, line.height ()};
        };
        if (style.chip.isValid () && block_format.hasProperty (ChipStart))
          {
            DubxHighlight::paintChip (p, token_rect (block_format.intProperty (ChipStart),
                                                     block_format.intProperty (ChipLength)), style.chip);
          }
        for (auto it = block.begin (); !it.atEnd (); ++it)
          {
            auto const fragment = it.fragment ();
            if (!fragment.isValid ()) continue;
            auto const char_format = fragment.charFormat ();
            auto const token_background = char_format.colorProperty (TokenBackground);
            if (!token_background.isValid ()) continue;
            auto const token = DubxHighlight::tokenStyle (token_background, char_format.colorProperty (TokenForeground),
                                                          style, look);
            DubxHighlight::paintChip (p, token_rect (fragment.position () - block.position (), fragment.length ()),
                                      token.chip);
          }
      });
  }
  QTextEdit::paintEvent (event);
  // A selection is drawn by QTextEdit over the rows and takes the chips' grounds with it; the
  // chips under it come back on top with their own text, so a selected row still says what
  // it is (a CQ, a call to me) and its key word stays readable.
  auto const selection = textCursor ();
  if (selection.hasSelection ())
    {
      QPainter p {viewport ()};
      p.setClipRegion (event->region ());
      p.setRenderHint (QPainter::TextAntialiasing);
      int const from = selection.selectionStart ();
      int const to = selection.selectionEnd ();
      auto const& plain = DubxTheme::colorsFor (look).text;
      for_visible_rows (*this, event->rect (), [&] (QTextBlock const& block, QRectF const&, QPointF const& offset) {
          if (block.position () + block.length () <= from || block.position () >= to) return;
          auto const block_format = block.blockFormat ();
          auto const style = row_style (block_format, look);
          auto const * text_layout = block.layout ();
          if (!text_layout || text_layout->lineCount () < 1) return;
          auto const line = text_layout->lineAt (0);
          auto const origin = text_layout->position () + offset;
          auto const text = block.text ();
          auto const again = [&] (int start, int length, QColor const& chip, QColor const& ink) {
            int const first = block.position () + start;
            if (!chip.isValid () || length <= 0 || first + length <= from || first >= to) return;
            auto const x0 = line.cursorToX (start);
            auto const x1 = line.cursorToX (start + length);
            QRectF const token {origin.x () + x0, origin.y () + line.y (), x1 - x0, line.height ()};
            DubxHighlight::paintChip (p, token, chip);
            p.setFont (char_font_);
            p.setPen (ink.isValid () ? ink : plain);
            p.drawText (QPointF {token.left (), token.top () + line.ascent ()}, text.mid (start, length));
          };
          if (style.chip.isValid () && block_format.hasProperty (ChipStart))
            {
              again (block_format.intProperty (ChipStart), block_format.intProperty (ChipLength), style.chip, style.chipText);
            }
          for (auto it = block.begin (); !it.atEnd (); ++it)
            {
              auto const fragment = it.fragment ();
              if (!fragment.isValid ()) continue;
              auto const char_format = fragment.charFormat ();
              auto const token_background = char_format.colorProperty (TokenBackground);
              if (!token_background.isValid ()) continue;
              auto const token = DubxHighlight::tokenStyle (token_background, char_format.colorProperty (TokenForeground),
                                                            style, look);
              again (fragment.position () - block.position (), fragment.length (), token.chip,
                     token.text.isValid () ? token.text : style.text);
            }
        });
    }
  if (arrival_timer_.isActive ())
    {
      QPainter p {viewport ()};
      p.setClipRegion (event->region ());
      auto const now = arrival_clock_.elapsed ();
      auto const& pane = DubxTheme::colorsFor (look).panel;
      for_visible_rows (*this, event->rect (), [&] (QTextBlock const& block, QRectF const& row, QPointF const&) {
          auto const * arrival = dynamic_cast<Arrival const *> (block.userData ());
          if (!arrival || now - arrival->start_ >= arrival->duration_) return;
          DubxHighlight::paintArrival (p, row, row_style (block.blockFormat (), look), pane,
                                       qreal (now - arrival->start_) / arrival->duration_);
        });
    }
}

void DisplayText::startArrival (QTextBlock row, int duration)
{
  if (!row.isValid () || !isVisible () || !DubxTheme::animations ()) return;
  // the block's user data may be somebody else's (the JTTY lines tag their blocks): leave it
  if (row.userData () && !dynamic_cast<Arrival *> (row.userData ())) return;
  auto const now = arrival_clock_.elapsed ();
  row.setUserData (new Arrival {now, duration});   // the block owns it: a row dropped at the top takes it along
  arrival_deadline_ = qMax (arrival_deadline_, now + duration);
  if (!arrival_timer_.isActive ()) arrival_timer_.start ();
}

void DisplayText::arrivalTick ()
{
  // one repaint per frame, of the rows still arriving only, however many came in at once
  auto const now = arrival_clock_.elapsed ();
  if (now >= arrival_deadline_ || !DubxTheme::animations ())
    {
      arrival_timer_.stop ();
      viewport ()->update ();           // the last frame: every row as it stays
      return;
    }
  QRectF moving;
  for_visible_rows (*this, viewport ()->rect (), [&] (QTextBlock const& block, QRectF const& row, QPointF const&) {
      auto const * arrival = dynamic_cast<Arrival const *> (block.userData ());
      if (arrival && now - arrival->start_ < arrival->duration_ + 2 * arrival_timer_.interval ())
        {
          moving |= row;
        }
    });
  if (!moving.isEmpty ()) viewport ()->update (moving.toAlignedRect ());
}

// Copy: in the modern looks the text colours belong to the look (light text for the dark
// one) and the row colours are not in the document, so the clipboard gets the text alone
// instead of rich text that would be unreadable on somebody's white page.
QMimeData * DisplayText::createMimeDataFromSelection () const
{
  if (!DubxTheme::modern ()) return QTextEdit::createMimeDataFromSelection ();
  auto * data = new QMimeData;
  data->setText (textCursor ().selection ().toPlainText ());
  return data;
}

void DisplayText::changeEvent (QEvent * event)
{
  QTextEdit::changeEvent (event);
  if ((event->type () == QEvent::StyleChange || event->type () == QEvent::PaletteChange)
      && styled_look_ != static_cast<int> (DubxTheme::look ()))
    {
      restyle ();
    }
  if (event->type () == QEvent::StyleChange || event->type () == QEvent::FontChange)
    {
      fitWholeRows ();
    }
}

// Another look: format the rows again from the colours they were asked to have.
void DisplayText::restyle ()
{
  auto const look = DubxTheme::look ();
  styled_look_ = static_cast<int> (look);
  bool const modern = DubxTheme::modern ();
  arrival_timer_.stop ();
  if (document ()->isEmpty ()) return;

  auto * vertical_scroll_bar = verticalScrollBar ();
  auto const scroll_position = vertical_scroll_bar->value ();
  struct Piece
  {
    int position_;
    int length_;
    QTextCharFormat format_;
  };
  QTextCursor cursor {document ()};
  cursor.beginEditBlock ();
  for (auto block = document ()->begin (); block.isValid (); block = block.next ())
    {
      auto block_format = block.blockFormat ();
      bool const styled = is_styled (block_format);
      auto const bg = block_format.colorProperty (SourceBackground);
      auto const fg = block_format.colorProperty (SourceForeground);
      auto const style = row_style (block_format, look);
      QColor row_text;
      if (modern)
        {
          row_text = style.text;
        }
      else if (fg.isValid ())
        {
          row_text = fg;
        }
      else if (bg.isValid () && bg.alpha () > 0)
        {
          row_text = classic_text_on (bg);
        }
      if (styled)
        {
          if (!modern && bg.isValid ()) block_format.setBackground (bg); else block_format.clearBackground ();
          cursor.setPosition (block.position ());
          cursor.setBlockFormat (block_format);
        }

      QVector<Piece> pieces;
      for (auto it = block.begin (); !it.atEnd (); ++it)
        {
          auto const fragment = it.fragment ();
          if (fragment.isValid ()) pieces.append (Piece {fragment.position (), fragment.length (), fragment.charFormat ()});
        }
      for (auto& piece : pieces)
        {
          auto const token_bg = piece.format_.colorProperty (TokenBackground);
          auto const token_fg = piece.format_.colorProperty (TokenForeground);
          bool const token = token_bg.isValid () || token_fg.isValid ();
          if (!token && !styled) continue;
          piece.format_.clearBackground ();
          piece.format_.clearForeground ();
          if (row_text.isValid ()) piece.format_.setForeground (row_text);
          if (token && modern)
            {
              auto const token_style = DubxHighlight::tokenStyle (token_bg, token_fg, style, look);
              if (token_style.text.isValid ()) piece.format_.setForeground (token_style.text);
            }
          else if (token)
            {
              if (token_bg.isValid ()) piece.format_.setBackground (token_bg);
              if (token_fg.isValid ()) piece.format_.setForeground (token_fg);
            }
          cursor.setPosition (piece.position_);
          cursor.setPosition (piece.position_ + piece.length_, QTextCursor::KeepAnchor);
          cursor.setCharFormat (piece.format_);
        }
      if (modern && style.chipText.isValid () && block_format.hasProperty (ChipStart))
        {
          auto const start = block.position () + block_format.intProperty (ChipStart);
          cursor.setPosition (start);
          cursor.setPosition (start + block_format.intProperty (ChipLength), QTextCursor::KeepAnchor);
          QTextCharFormat chip_format;
          chip_format.setForeground (style.chipText);
          cursor.mergeCharFormat (chip_format);
        }
    }
  cursor.endEditBlock ();
  vertical_scroll_bar->setValue (scroll_position);
  viewport ()->update ();
}

void DisplayText::AudioAlerts()
{
#ifdef WIN32
  if(m_config->alert_Enabled()) {
        QAudioOutput info(QAudioDeviceInfo::defaultOutputDevice());
        QString audioPath = m_config->voice_directory ().absolutePath () + QChar {'/'};
        QAudioFormat format;
        format.setCodec("audio/pcm");
        format.setSampleRate (48000);
        format.setChannelCount (1);
        format.setSampleSize (16);
        format.setSampleType(QAudioFormat::SignedInt);
        QAudioOutput* audio;
        audio = new QAudioOutput(format, this);
        connect(audio, SIGNAL(stateChanged(QAudio::State)), this, SLOT(handleStateChanged(QAudio::State)));
#else
  if(m_config->alert_Enabled()) {
        QString audioPath = m_config->voice_directory ().absolutePath () + QChar {'/'};
#endif
#ifdef WIN32
        QFile *effect2 = new QFile(this);
        QFile *effect3 = new QFile(this);
        QFile *effect4 = new QFile(this);
        QFile *effect5 = new QFile(this);
        QFile *effect6 = new QFile(this);
        QFile *effect7 = new QFile(this);
        QFile *effect8 = new QFile(this);
        QFile *effect9 = new QFile(this);
        QFile *effect10 = new QFile(this);
        QFile *effect11 = new QFile(this);
        QFile *effect12 = new QFile(this);
        QFile *effect13 = new QFile(this);
        effect2->setFileName(QString("%1/%2").arg(audioPath, "MyCall.wav"));
        effect3->setFileName(QString("%1/%2").arg(audioPath, "DXCC.wav"));
        effect4->setFileName(QString("%1/%2").arg(audioPath, "DXCCOnBand.wav"));
        effect5->setFileName(QString("%1/%2").arg(audioPath, "Continent.wav"));
        effect6->setFileName(QString("%1/%2").arg(audioPath, "ContinentOnBand.wav"));
        effect7->setFileName(QString("%1/%2").arg(audioPath, "CQZone.wav"));
        effect8->setFileName(QString("%1/%2").arg(audioPath, "CQZoneOnBand.wav"));
        effect9->setFileName(QString("%1/%2").arg(audioPath, "ITUZone.wav"));
        effect10->setFileName(QString("%1/%2").arg(audioPath, "ITUZoneOnBand.wav"));
        effect11->setFileName(QString("%1/%2").arg(audioPath, "Grid.wav"));
        effect12->setFileName(QString("%1/%2").arg(audioPath, "GridOnBand.wav"));
        effect13->setFileName(QString("%1/%2").arg(audioPath, "CQ.wav"));
#endif
        static int startIndex = 0;
        int nextStartIndex = startIndex +1;
        switch (startIndex) {
        case 0:
            if (play_MyCall) {
#ifdef WIN32
                effect2->open(QIODevice::ReadOnly);
                audio->start(effect2);
#else
                QSound::play(audioPath + "MyCall.wav");  // for Linux and macOS
#endif
                play_MyCall = false;
                alertsTimer.start (1000);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 1:
            if (play_DXCC) {
#ifdef WIN32
                effect3->open(QIODevice::ReadOnly);
                audio->start(effect3);
#else
                QSound::play(audioPath + "DXCC.wav");  // for Linux and macOS
#endif
                play_DXCC = false;
                play_DXCCOB = false;
                alertsTimer.start (1200);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 2:
            if (play_DXCCOB && !play_DXCC) {
#ifdef WIN32
                effect4->open(QIODevice::ReadOnly);
                audio->start(effect4);
#else
                QSound::play(audioPath + "DXCCOnBand.wav");  // for Linux and macOS
#endif
                play_DXCCOB = false;
                alertsTimer.start (1800);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 3:
            if (play_Continent) {
#ifdef WIN32
                effect5->open(QIODevice::ReadOnly);
                audio->start(effect5);
#else
                QSound::play(audioPath + "Continent.wav");  // for Linux and macOS
#endif
                play_Continent = false;
                play_ContinentOB = false;
                play_GridOB = false;
                play_CQZOB = false;
                play_ITUZOB = false;
                alertsTimer.start (1000);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 4:
            if (play_ContinentOB && !play_Continent) {
#ifdef WIN32
                effect6->open(QIODevice::ReadOnly);
                audio->start(effect6);
#else
                QSound::play(audioPath + "ContinentOnBand.wav");  // for Linux and macOS
#endif
                play_ContinentOB = false;
                play_GridOB = false;
                play_CQZOB = false;
                play_ITUZOB = false;
                alertsTimer.start (2000);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 5:
            if (play_CQZ) {
#ifdef WIN32
                effect7->open(QIODevice::ReadOnly);
                audio->start(effect7);
#else
                QSound::play(audioPath + "CQZone.wav");  // for Linux and macOS
#endif
                play_CQZ = false;
                play_CQZOB = false;
                alertsTimer.start (1500);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 6:
            if (play_CQZOB && !play_CQZ) {
#ifdef WIN32
                effect8->open(QIODevice::ReadOnly);
                audio->start(effect8);
#else
                QSound::play(audioPath + "CQZoneOnBand.wav");  // for Linux and macOS
#endif
                play_CQZOB = false;
                alertsTimer.start (1800);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 7:
            if (play_ITUZ) {
#ifdef WIN32
                effect9->open(QIODevice::ReadOnly);
                audio->start(effect9);
#else
                QSound::play(audioPath + "ITUZone.wav");  // for Linux and macOS
#endif
                play_ITUZ = false;
                play_ITUZOB = false;
                play_GridOB = false;
                alertsTimer.start (1500);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 8:
            if (play_ITUZOB && !(play_ITUZ)) {
#ifdef WIN32
                effect10->open(QIODevice::ReadOnly);
                audio->start(effect10);
#else
                QSound::play(audioPath + "ITUZoneOnBand.wav");  // for Linux and macOS
#endif
                play_ITUZOB = false;
                play_GridOB = false;
                alertsTimer.start (1900);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 9:
            if (play_Grid) {
#ifdef WIN32
                effect11->open(QIODevice::ReadOnly);
                audio->start(effect11);
#else
                QSound::play(audioPath + "Grid.wav");  // for Linux and macOS
#endif
                play_Grid = false;
                play_GridOB = false;
                alertsTimer.start (1000);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 10:
            if (play_GridOB && !play_Grid) {
#ifdef WIN32
                effect12->open(QIODevice::ReadOnly);
                audio->start(effect12);
#else
                QSound::play(audioPath + "GridOnBand.wav");  // for Linux and macOS
#endif
                play_GridOB = false;
                alertsTimer.start (1500);
                startIndex = nextStartIndex;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 11:
            if (play_CQ) {
#ifdef WIN32
                effect13->open(QIODevice::ReadOnly);
                audio->start(effect13);
#else
                QSound::play(audioPath + "CQ.wav");  // for Linux and macOS
#endif
                play_CQ = false;
                alertsTimer.start (1000);
                nextStartIndex++;
                return;
            } else {
                nextStartIndex++;
            }
            Q_FALLTHROUGH();
        case 12:
            // stop any running alerts timer, clear temp data, and restart alerts timer
            alertsTimer.stop ();
#ifdef WIN32
            effect2->close();
            effect2->deleteLater();
            effect3->close();
            effect3->deleteLater();
            effect4->close();
            effect4->deleteLater();
            effect5->close();
            effect5->deleteLater();
            effect6->close();
            effect6->deleteLater();
            effect7->close();
            effect7->deleteLater();
            effect8->close();
            effect8->deleteLater();
            effect9->close();
            effect9->deleteLater();
            effect10->close();
            effect10->deleteLater();
            effect11->close();
            effect11->deleteLater();
            effect12->close();
            effect12->deleteLater();
            effect13->close();
            effect13->deleteLater();
            audio->deleteLater();  // remove QAudioSink to avoid a memory leak
#endif
            alertsTimer.start (1250);
            startIndex = 0;
            return;
        }
  }
}
