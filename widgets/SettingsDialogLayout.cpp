#include "SettingsDialogLayout.hpp"

#include <algorithm>
#include <functional>
#include <memory>

#include <QApplication>
#include <QBoxLayout>
#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLayout>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSizePolicy>
#include <QString>
#include <QTableView>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QVector>
#include <QWidget>

#include "ui_Configuration.h"

namespace
{
  char const scroll_area_marker[] = "wsjtxSettingsPageScrollArea";
  char const wheel_forwarder_marker[] = "wsjtxSettingsWheelForwarder";

  class WheelEventForwarder final : public QObject
  {
  public:
    WheelEventForwarder (QWidget * source, QScrollArea * target)
      : QObject {source}
      , target_ {target}
    {
      source->installEventFilter (this);
    }

  protected:
    bool eventFilter (QObject * watched, QEvent * event) override
    {
      if (event->type () == QEvent::Wheel && target_
          && (target_->horizontalScrollBar ()->maximum ()
              > target_->horizontalScrollBar ()->minimum ()
              || target_->verticalScrollBar ()->maximum ()
                 > target_->verticalScrollBar ()->minimum ()))
        {
          event->ignore ();
          QApplication::sendEvent (target_->viewport (), event);
          return true;
        }

      return QObject::eventFilter (watched, event);
    }

  private:
    QPointer<QScrollArea> target_;
  };

  QScrollArea * findPageScrollArea (QWidget * page)
  {
    if (!page)
      {
        return nullptr;
      }

    for (auto * scroll_area : page->findChildren<QScrollArea *> (QString {}, Qt::FindDirectChildrenOnly))
      {
        if (scroll_area->property (scroll_area_marker).toBool ())
          {
            return scroll_area;
          }
      }

    return nullptr;
  }

  QScrollArea * createScrollArea (QWidget * page, QWidget * content)
  {
    auto * scroll_area = new QScrollArea {page};
    scroll_area->setObjectName (page->objectName () + "_scroll_area");
    scroll_area->setProperty (scroll_area_marker, true);
    scroll_area->setFrameShape (QFrame::NoFrame);
    scroll_area->setFocusPolicy (Qt::NoFocus);
    scroll_area->setSizePolicy (QSizePolicy::Expanding, QSizePolicy::Expanding);
    scroll_area->setSizeAdjustPolicy (QAbstractScrollArea::AdjustIgnored);
    scroll_area->setHorizontalScrollBarPolicy (Qt::ScrollBarAsNeeded);
    scroll_area->setVerticalScrollBarPolicy (Qt::ScrollBarAsNeeded);
    scroll_area->setWidgetResizable (true);
    scroll_area->setWidget (content);
    scroll_area->viewport ()->setFocusPolicy (Qt::NoFocus);
    scroll_area->viewport ()->setBackgroundRole (page->backgroundRole ());
    scroll_area->viewport ()->setAutoFillBackground (true);
    scroll_area->horizontalScrollBar ()->setFocusPolicy (Qt::NoFocus);
    scroll_area->verticalScrollBar ()->setFocusPolicy (Qt::NoFocus);

    QObject::connect (qApp, &QApplication::focusChanged, scroll_area,
                      [scroll_area, content] (QWidget *, QWidget * focused) {
                        if (focused && (focused == content || content->isAncestorOf (focused)))
                          {
                            QPointer<QWidget> target {focused};
                            QTimer::singleShot (0, scroll_area, [scroll_area, content, target] {
                                if (target && (target == content || content->isAncestorOf (target)))
                                  {
                                    auto const margin = qMax (4, scroll_area->fontMetrics ().height () / 2);
                                    scroll_area->ensureWidgetVisible (target, margin, margin);
                                  }
                              });
                          }
                      });

    return scroll_area;
  }

  QWidget * createContent (QWidget * page)
  {
    auto * content = new QWidget;
    content->setObjectName (page->objectName () + "_scroll_content");
    content->setFocusPolicy (Qt::NoFocus);
    content->setSizePolicy (QSizePolicy::Expanding, QSizePolicy::Expanding);
    content->setBackgroundRole (page->backgroundRole ());
    content->setAutoFillBackground (true);
    return content;
  }

  QScrollArea * installPageScrollArea (QWidget * page)
  {
    if (!page)
      {
        return nullptr;
      }

    if (auto * scroll_area = findPageScrollArea (page))
      {
        return scroll_area;
      }

    auto * content_layout = page->layout ();
    if (!content_layout)
      {
        return nullptr;
      }

    auto * content = createContent (page);
    content->setLayout (content_layout);
    content_layout->setSizeConstraint (QLayout::SetMinAndMaxSize);

    auto * scroll_area = createScrollArea (page, content);

    auto * page_layout = new QVBoxLayout {page};
    page_layout->setContentsMargins (0, 0, 0, 0);
    page_layout->setSpacing (0);
    page_layout->addWidget (scroll_area);

    return scroll_area;
  }

  void keepOneTableRowVisible (QTableView * table)
  {
    if (!table)
      {
        return;
      }

    auto const header_height = table->horizontalHeader ()->sizeHint ().height ();
    auto const row_height = table->fontMetrics ().height () + 4;
    table->setMinimumHeight (header_height + row_height + 2 * table->frameWidth ());
  }

  void forwardWheelEvents (QWidget * source, QScrollArea * target)
  {
    if (!source || !target || source->property (wheel_forwarder_marker).toBool ())
      {
        return;
      }

    source->setProperty (wheel_forwarder_marker, true);
    new WheelEventForwarder {source, target};
  }
}

namespace
{
  //
  // Pages that take a narrower arrangement where the window is narrow
  //
  // A page is designed for a wide window.  Where the view is narrower than that design needs,
  // the page is put into the next arrangement of its list (three columns of check boxes become
  // two and then one, a row of buttons goes under its label, a long text wraps), so that the
  // page is moved up and down only, never sideways.  The controls themselves are the same
  // objects all the time: only their layout items change places, and the arrangement as
  // designed comes back exactly when the room is there again.
  //
  char const arranger_name[] = "dubxSettingsPageArranger";
  char const least_width_property[] = "dubxSettingsLeastWidth";

  QList<QWidget *> widgetsOf (QLayoutItem * item)
  {
    QList<QWidget *> widgets;
    if (auto * widget = item->widget ())
      {
        widgets.append (widget);
      }
    else if (auto * layout = item->layout ())
      {
        for (int index = 0; index < layout->count (); ++index)
          {
            widgets.append (widgetsOf (layout->itemAt (index)));
          }
      }
    return widgets;
  }

  void addToGrid (QGridLayout * grid, QLayoutItem * item, int row, int column, int row_span,
                  int column_span, Qt::Alignment alignment)
  {
    if (auto * layout = item->layout ())
      {
        grid->addLayout (layout, row, column, row_span, column_span, alignment);
      }
    else
      {
        grid->addItem (item, row, column, row_span, column_span, alignment);
      }
  }

  void addToBox (QBoxLayout * box, QLayoutItem * item)
  {
    if (auto * layout = item->layout ())
      {
        box->addLayout (layout);
      }
    else
      {
        box->addItem (item);
      }
  }

  // A grid of controls designed in several columns that can be put into fewer.
  //
  // The grid is read as units: what one cell of a designed column holds (a check box, or a
  // check box with the spin boxes that follow it in the same row), a label with the field that
  // takes the rest of its row, a line that spans the whole grid.  In a narrower arrangement
  // the units keep their order down the designed columns and fill the new columns evenly;
  // the lines that span the grid follow below.  A row of controls that is one layout in the
  // design (the two watchdog timers) is taken apart into its halves.
  class FlowGrid final
  {
  public:
    FlowGrid (QGridLayout * grid, int columns, QList<QWidget *> const& whole_rows = {},
              QBoxLayout * split = nullptr)
      : grid_ {grid}
      , columns_ {columns}
      , arranged_ {columns}
      , split_ {split}
    {
      for (int index = 0; index < grid_->count (); ++index)
        {
          Cell cell;
          cell.item = grid_->itemAt (index);
          grid_->getItemPosition (index, &cell.row, &cell.column, &cell.rowSpan, &cell.columnSpan);
          cell.alignment = cell.item->alignment ();
          cells_.append (cell);
          ours_.insert (cell.item);
          if (cell.item->spacerItem ())
            {
              spacers_.append (cell.item);
            }
        }
      for (int column = 0; column < grid_->columnCount (); ++column)
        {
          stretches_.append (grid_->columnStretch (column));
        }
      if (split_)
        {
          for (int index = 0; index < split_->count (); ++index)
            {
              splitItems_.append (split_->itemAt (index));
              splitStretches_.append (split_->stretch (index));
              ours_.insert (split_->itemAt (index));
              if (split_->itemAt (index)->spacerItem ())
                {
                  spacers_.append (split_->itemAt (index));
                }
            }
        }

      auto sorted = cells_;
      std::stable_sort (sorted.begin (), sorted.end (), [] (Cell const& lhs, Cell const& rhs) {
          return lhs.row != rhs.row ? lhs.row < rhs.row : lhs.column < rhs.column;
        });
      for (auto const& cell : sorted)
        {
          if (cell.item->spacerItem ())
            {
              continue;         // spacers belong to the design only
            }
          auto const first = qMin (cell.column, columns_ - 1);
          auto const last = qMin (cell.column + cell.columnSpan - 1, columns_ - 1);
          int at = -1;
          for (int index = 0; index < units_.size (); ++index)
            {
              if (units_[index].row == cell.row && units_[index].column == first)
                {
                  at = index;
                }
            }
          if (at < 0)
            {
              units_.append ({{}, cell.row, first, false});
              at = units_.size () - 1;
            }
          units_[at].items.append (cell.item);
          if (last > first || (cell.item->widget () && whole_rows.contains (cell.item->widget ())))
            {
              units_[at].wholeRow = true;
            }
        }
      // a label alone in front of a field that takes the rest of the row belongs to that field
      for (int index = 0; index < units_.size (); ++index)
        {
          if (!units_[index].wholeRow || units_[index].column == 0)
            {
              continue;
            }
          for (int other = 0; other < units_.size (); ++other)
            {
              auto const& label = units_[other];
              if (other != index && label.row == units_[index].row
                  && label.column == units_[index].column - 1 && label.items.size () == 1
                  && qobject_cast<QLabel *> (label.items.first ()->widget ()))
                {
                  units_[index].items.prepend (label.items.first ());
                  units_[index].column = label.column;
                  units_.remove (other);
                  if (other < index)
                    {
                      --index;
                    }
                  break;
                }
            }
        }
      for (auto& unit : units_)
        {
          if (split_ && unit.items.size () == 1 && unit.items.first () == split_)
            {
              unit.wholeRow = false;    // its halves are units of the flow
            }
        }
    }

    ~FlowGrid ()
    {
      if (arranged_ == columns_)
        {
          return;               // everything is in the layouts, which own it
        }
      // What a narrow arrangement leaves out is not owned by any layout.  (Everything else
      // may be gone already with the layouts: it is not looked at here.)
      qDeleteAll (spacers_);
      if (splitApart_)
        {
          delete split_;
        }
    }

    FlowGrid (FlowGrid const&) = delete;
    FlowGrid& operator = (FlowGrid const&) = delete;

    int columns () const {return columns_;}
    int arranged () const {return arranged_;}

    // the controls in the order they are met along the rows, empty as designed
    QList<QWidget *> order () const {return order_;}

    void arrange (int columns)
    {
      columns = qBound (1, columns, columns_);
      if (columns == arranged_)
        {
          return;
        }
      takeApart ();
      order_.clear ();
      if (columns == columns_)
        {
          if (split_ && splitApart_)
            {
              for (int index = 0; index < splitItems_.size (); ++index)
                {
                  addToBox (split_, splitItems_[index]);
                  split_->setStretch (index, splitStretches_[index]);
                }
              splitApart_ = false;
            }
          for (auto const& cell : cells_)
            {
              addToGrid (grid_, cell.item, cell.row, cell.column, cell.rowSpan, cell.columnSpan,
                         cell.alignment);
            }
          for (int column = 0; column < stretches_.size (); ++column)
            {
              grid_->setColumnStretch (column, stretches_[column]);
            }
        }
      else
        {
          if (split_ && !splitApart_)
            {
              while (split_->takeAt (0)) {}
              splitApart_ = true;
            }
          auto units = units_;
          std::stable_sort (units.begin (), units.end (), [] (Unit const& lhs, Unit const& rhs) {
              return lhs.column != rhs.column ? lhs.column < rhs.column : lhs.row < rhs.row;
            });
          QVector<QVector<QLayoutItem *>> flow;
          for (auto const& unit : units)
            {
              if (unit.wholeRow)
                {
                  continue;
                }
              if (split_ && unit.items.size () == 1 && unit.items.first () == split_)
                {
                  QVector<QLayoutItem *> part;
                  for (auto * item : splitItems_)
                    {
                      if (!item->spacerItem ())
                        {
                          part.append (item);
                        }
                      else if (!part.isEmpty ())
                        {
                          flow.append (part);
                          part.clear ();
                        }
                    }
                  if (!part.isEmpty ())
                    {
                      flow.append (part);
                    }
                }
              else
                {
                  flow.append (unit.items);
                }
            }
          if (columns == 1)
            {
              // push buttons one after the other share a line instead of each taking the
              // whole width of the page
              for (int index = flow.size () - 1; index > 0; --index)
                {
                  auto const is_button = [] (QVector<QLayoutItem *> const& items) {
                    return std::all_of (items.begin (), items.end (), [] (QLayoutItem * item) {
                        return qobject_cast<QPushButton *> (item->widget ()) != nullptr;
                      });
                  };
                  if (is_button (flow[index]) && is_button (flow[index - 1]))
                    {
                      flow[index - 1] += flow[index];
                      flow.remove (index);
                    }
                }
            }
          auto const count = flow.size ();
          auto const height = qMax (1, (count + columns - 1) / columns);
          for (int index = 0; index < count; ++index)
            {
              place (flow[index], index % height, index / height, 1);
            }
          for (int row = 0; row < height; ++row)
            {
              for (int column = 0; column < columns; ++column)
                {
                  auto const index = column * height + row;
                  if (index < count)
                    {
                      for (auto * item : flow[index])
                        {
                          order_.append (widgetsOf (item));
                        }
                    }
                }
            }
          std::stable_sort (units.begin (), units.end (), [] (Unit const& lhs, Unit const& rhs) {
              return lhs.row < rhs.row;
            });
          auto row = count ? height : 0;
          for (auto const& unit : units)
            {
              if (unit.wholeRow)
                {
                  place (unit.items, row++, 0, columns);
                  for (auto * item : unit.items)
                    {
                      order_.append (widgetsOf (item));
                    }
                }
            }
          for (int column = 0; column < grid_->columnCount (); ++column)
            {
              grid_->setColumnStretch (column, column < columns ? 1 : 0);
            }
        }
      arranged_ = columns;
    }

  private:
    struct Cell
    {
      QLayoutItem * item;
      int row;
      int column;
      int rowSpan;
      int columnSpan;
      Qt::Alignment alignment;
    };

    struct Unit
    {
      QVector<QLayoutItem *> items;
      int row;
      int column;
      bool wholeRow;
    };

    Qt::Alignment alignmentOf (QLayoutItem * item) const
    {
      for (auto const& cell : cells_)
        {
          if (cell.item == item)
            {
              return cell.alignment;
            }
        }
      return {};
    }

    void place (QVector<QLayoutItem *> const& items, int row, int column, int span)
    {
      if (items.size () == 1)
        {
          addToGrid (grid_, items.first (), row, column, 1, span, alignmentOf (items.first ()));
          return;
        }
      auto * line = new QHBoxLayout;
      line->setContentsMargins (0, 0, 0, 0);
      if (grid_->horizontalSpacing () >= 0)
        {
          line->setSpacing (grid_->horizontalSpacing ());
        }
      for (auto * item : items)
        {
          item->setAlignment (Qt::Alignment {});
          addToBox (line, item);
        }
      line->addStretch (1);
      grid_->addLayout (line, row, column, 1, span);
      lines_.append (line);
    }

    void takeApart ()
    {
      for (auto * line : lines_)
        {
          while (auto * item = line->takeAt (0))
            {
              if (!ours_.contains (item))
                {
                  delete item;  // the stretch at the end of the line
                }
            }
        }
      while (grid_->takeAt (0)) {}
      qDeleteAll (lines_);
      lines_.clear ();
    }

    QGridLayout * grid_;
    int columns_;
    int arranged_;
    QBoxLayout * split_;
    bool splitApart_ {false};
    QVector<Cell> cells_;
    QVector<int> stretches_;
    QVector<QLayoutItem *> splitItems_;
    QVector<int> splitStretches_;
    QVector<QLayoutItem *> spacers_;    // of the grid and of the row that is taken apart
    QSet<QLayoutItem *> ours_;
    QVector<Unit> units_;
    QVector<QBoxLayout *> lines_;
    QList<QWidget *> order_;
  };

  // A control of a grid that takes another cell in the narrow arrangement.
  class GridMove final
  {
  public:
    GridMove (QGridLayout * grid, QWidget * widget, int row, int column, int row_span = 1,
              int column_span = 1)
      : grid_ {grid}
      , widget_ {widget}
      , narrow_ {row, column, row_span, column_span}
    {
      auto const index = grid_->indexOf (widget_);
      if (index >= 0)
        {
          grid_->getItemPosition (index, &wide_[0], &wide_[1], &wide_[2], &wide_[3]);
        }
      else
        {
          widget_ = nullptr;
        }
    }

    void arrange (bool narrow)
    {
      if (!widget_ || narrow == moved_)
        {
          return;
        }
      auto const index = grid_->indexOf (widget_);
      if (index < 0)
        {
          return;
        }
      auto * item = grid_->takeAt (index);
      auto const alignment = item->alignment ();
      auto const& to = narrow ? narrow_ : wide_;
      grid_->addItem (item, to[0], to[1], to[2], to[3], alignment);
      moved_ = narrow;
    }

  private:
    QGridLayout * grid_;
    QWidget * widget_;
    int narrow_[4];
    int wide_[4] {0, 0, 1, 1};
    bool moved_ {false};
  };

  // A row (a label and its buttons) that folds: the head above a row of the rest, then
  // everything one above the other.
  class FoldingRow final
  {
  public:
    enum Mode {AsDesigned, HeadAbove, Stacked};

    FoldingRow (QBoxLayout * box, int head)
      : box_ {box}
      , head_ {head}
      , direction_ {box->direction ()}
    {
      for (int index = 0; index < box_->count (); ++index)
        {
          items_.append (box_->itemAt (index));
          stretches_.append (box_->stretch (index));
        }
    }

    void arrange (Mode mode)
    {
      if (mode == mode_)
        {
          return;
        }
      if (line_)
        {
          while (line_->takeAt (0)) {}
        }
      while (box_->takeAt (0)) {}
      delete line_;
      line_ = nullptr;
      box_->setDirection (mode == AsDesigned ? direction_ : QBoxLayout::TopToBottom);
      for (int index = 0; index < items_.size (); ++index)
        {
          if (mode == HeadAbove && index >= head_)
            {
              if (!line_)
                {
                  line_ = new QHBoxLayout;
                  line_->setContentsMargins (0, 0, 0, 0);
                  line_->setSpacing (box_->spacing ());
                }
              addToBox (line_, items_[index]);
              line_->setStretch (line_->count () - 1, stretches_[index]);
            }
          else
            {
              addToBox (box_, items_[index]);
              if (mode == AsDesigned)
                {
                  box_->setStretch (index, stretches_[index]);
                }
            }
        }
      if (line_)
        {
          box_->addLayout (line_);
        }
      mode_ = mode;
    }

  private:
    QBoxLayout * box_;
    int head_;
    QBoxLayout::Direction direction_;
    QVector<QLayoutItem *> items_;
    QVector<int> stretches_;
    QBoxLayout * line_ {nullptr};
    Mode mode_ {AsDesigned};
  };

  // The arrangements of one page, and which of them is in force.
  class PageArranger final
    : public QObject
  {
  public:
    using Step = std::function<void (int level)>;
    using Order = std::function<QList<QWidget *> ()>;

    PageArranger (QScrollArea * area, int levels)
      : QObject {area}
      , area_ {area}
      , levels_ {qMax (1, levels)}
      , known_ (qMax (1, levels), -1)
    {
      setObjectName (arranger_name);
      area_->installEventFilter (this);
      area_->viewport ()->installEventFilter (this);
    }

    // host: the widget whose layout the step re-arranges
    void add (QWidget * host, Step step, Order order = {})
    {
      steps_.append ({host, std::move (step), std::move (order)});
    }

    int levels () const {return levels_;}
    int level () const {return level_;}

    void arrange (int level)
    {
      level = qBound (0, level, levels_ - 1);
      if (level == level_)
        {
          return;
        }
      auto * content = area_->widget ();
      for (auto const& step : steps_)
        {
          step.apply (level);
        }
      level_ = level;
      // the sizes that are remembered on the way up to the page are out of date now
      for (auto const& step : steps_)
        {
          for (auto * widget = step.host.data (); widget && widget != content;
               widget = widget->parentWidget ())
            {
              widget->updateGeometry ();
            }
        }
      if (content && content->layout ())
        {
          content->layout ()->invalidate ();
        }
    }

    // the width the page needs in the arrangement in force
    int neededWidth ()
    {
      auto * content = area_->widget ();
      auto const width = content && content->layout ()
        ? content->layout ()->totalMinimumSize ().width () : 0;
      known_[level_] = width;
      return width;
    }

    // the width the page needs in its narrowest arrangement; the arrangement in force is kept
    int narrowestWidth ()
    {
      QScopedValueRollback<bool> guard {busy_, true};
      auto const was = level_;
      arrange (levels_ - 1);
      auto const width = neededWidth ();
      arrange (was);
      return width;
    }

    void forget ()
    {
      known_.fill (-1);
    }

    // the widest arrangement the view has the room for
    void fit ()
    {
      auto * content = area_->widget ();
      if (busy_ || levels_ < 2 || !content || !content->layout ())
        {
          return;
        }
      QScopedValueRollback<bool> guard {busy_, true};
      auto const was = level_;
      auto const room = area_->viewport ()->width ();
      while (level_ < levels_ - 1 && neededWidth () > room)
        {
          arrange (level_ + 1);
        }
      while (level_ > 0 && (known_[level_ - 1] < 0 || known_[level_ - 1] <= room))
        {
          arrange (level_ - 1);
          if (neededWidth () > room)
            {
              arrange (level_ + 1);
              break;
            }
        }
      if (level_ != was)
        {
          content->layout ()->activate ();
        }
    }

    void fitLater ()
    {
      if (pending_)
        {
          return;
        }
      pending_ = true;
      QMetaObject::invokeMethod (this, [this] {
          pending_ = false;
          fit ();
        }, Qt::QueuedConnection);
    }

    QList<QWidget *> focusOrder (QList<QWidget *> stops) const
    {
      for (auto const& step : steps_)
        {
          if (!step.order)
            {
              continue;
            }
          auto const order = step.order ();
          if (order.isEmpty ())
            {
              continue;
            }
          QVector<int> places;
          QList<QWidget *> moved;
          for (int index = 0; index < stops.size (); ++index)
            {
              if (order.contains (stops[index]))
                {
                  places.append (index);
                  moved.append (stops[index]);
                }
            }
          std::stable_sort (moved.begin (), moved.end (), [&order] (QWidget * lhs, QWidget * rhs) {
              return order.indexOf (lhs) < order.indexOf (rhs);
            });
          for (int index = 0; index < places.size (); ++index)
            {
              stops[places[index]] = moved[index];
            }
        }
      return stops;
    }

  protected:
    bool eventFilter (QObject * watched, QEvent * event) override
    {
      if ((watched == area_->viewport () && event->type () == QEvent::Resize)
          || (watched == area_ && event->type () == QEvent::Show))
        {
          fitLater ();
        }
      return QObject::eventFilter (watched, event);
    }

  private:
    struct Part
    {
      QPointer<QWidget> host;
      Step apply;
      Order order;
    };

    QScrollArea * area_;
    int levels_;
    int level_ {0};
    QVector<int> known_;        // the width each arrangement needed when it was last measured
    QVector<Part> steps_;
    bool busy_ {false};
    bool pending_ {false};
  };

  PageArranger * arrangerOf (QScrollArea * area)
  {
    return area ? static_cast<PageArranger *> (
      area->findChild<QObject *> (arranger_name, Qt::FindDirectChildrenOnly)) : nullptr;
  }

  void wrapWhenNarrow (PageArranger * arranger, QLabel * label, int from_level = 1)
  {
    auto const designed = label->wordWrap ();
    arranger->add (label, [label, designed, from_level] (int level) {
        label->setWordWrap (designed || level >= from_level);
      });
  }

  void installArrangements (Ui::configuration_dialog const& ui)
  {
    // General: three columns of check boxes, then two, then one
    if (auto * area = findPageScrollArea (ui.general_tab))
      {
        auto * arranger = new PageArranger {area, 3};
        auto const flow = [arranger] (QWidget * host, std::shared_ptr<FlowGrid> grid) {
          arranger->add (host, [grid] (int level) {grid->arrange (grid->columns () - level);},
                         [grid] {return grid->order ();});
        };
        flow (ui.display_group_box, std::make_shared<FlowGrid> (
                ui.gridLayout_4, 3, QList<QWidget *> {ui.cbDisableHighDpi}));
        flow (ui.behaviour_group_box, std::make_shared<FlowGrid> (
                ui.gridLayout_8, 3, QList<QWidget *> {}, ui.TxWatchdog_Layout));
        flow (ui.additional_features_box, std::make_shared<FlowGrid> (ui.gridLayout_17, 3));
      }

    // Radio: "Halt Tx when SWR > 2.5" on a row of its own; then the Hamlib version wraps and
    // the third choice of the split operation goes under the first two
    if (auto * area = findPageScrollArea (ui.radio_tab))
      {
        auto * arranger = new PageArranger {area, 3};
        auto swr = std::make_shared<GridMove> (ui.gridLayout_25, ui.check_SWR_check_box, 4, 0);
        arranger->add (ui.rig_data_group_box, [swr] (int level) {swr->arrange (level >= 1);});
        auto split = std::make_shared<GridMove> (ui.gridLayout_12, ui.split_emulate_radio_button,
                                                 1, 0, 1, 2);
        arranger->add (ui.split_operation_group_box, [split] (int level) {split->arrange (level >= 2);});
        wrapWhenNarrow (arranger, ui.in_use, 2);
        wrapWhenNarrow (arranger, ui.backed_up, 2);
      }

    // Logging: the two check boxes at the right of "Log automatically" get rows of their own
    if (auto * area = findPageScrollArea (ui.reporting_tab))
      {
        auto * arranger = new PageArranger {area, 2};
        auto grids = std::make_shared<GridMove> (ui.gridLayout_14, ui.cbZZ00, 2, 0);
        auto digits = std::make_shared<GridMove> (ui.gridLayout_14, ui.cbLog4digitGrids, 3, 0);
        arranger->add (ui.logging_group_box, [grids, digits] (int level) {
            grids->arrange (level >= 1);
            digits->arrange (level >= 1);
          });
      }

    // Colors: the CALL3 buttons go under their label, then one above the other
    if (auto * area = findPageScrollArea (ui.colors_tab))
      {
        auto * arranger = new PageArranger {area, 3};
        auto call3 = std::make_shared<FoldingRow> (ui.call3_horizontalLayout, 1);
        arranger->add (ui.call3_groupBox, [call3] (int level) {
            call3->arrange (level >= 2 ? FoldingRow::Stacked
                            : level == 1 ? FoldingRow::HeadAbove : FoldingRow::AsDesigned);
          });
      }

    // Alerts: the explanations wrap
    if (auto * area = findPageScrollArea (ui.alerts_tab))
      {
        auto * arranger = new PageArranger {area, 2};
        for (auto * label : {ui.label_17, ui.label_19, ui.label_20, ui.label_21, ui.label_22,
                             ui.label_23, ui.label_24})
          {
            wrapWhenNarrow (arranger, label);
          }
      }
  }
}

void SettingsDialogLayout::install (Ui::configuration_dialog const& ui)
{
  for (auto * page : {
       ui.general_tab,
       ui.radio_tab,
       ui.audio_tab,
       ui.reporting_tab,
       ui.colors_tab,
       ui.advanced_tab,
       ui.alerts_tab,
       ui.filters_tab,
       })
    {
      installPageScrollArea (page);
    }

  keepOneTableRowVisible (ui.frequencies_table_view);
  keepOneTableRowVisible (ui.stations_table_view);
  forwardWheelEvents (ui.highlighting_list_view->viewport (),
                      findPageScrollArea (ui.colors_tab));
  ui.configuration_tabs->tabBar ()->setUsesScrollButtons (true);
  installArrangements (ui);
}

QScrollArea * SettingsDialogLayout::pageScrollArea (QWidget * page)
{
  return findPageScrollArea (page);
}

QSize SettingsDialogLayout::preferredWindowSize (QDialog& dialog,
                                                 Ui::configuration_dialog const& ui)
{
  dialog.ensurePolished ();
  dialog.layout ()->activate ();
  auto required_size = dialog.sizeHint ();
  auto least_width = dialog.minimumSizeHint ().width ();
  auto * selected_page = ui.configuration_tabs->currentWidget ();
  struct PageGeometry
  {
    QScrollArea * scrollArea;
    QSize chromeSize;
  };
  QVector<PageGeometry> page_geometries;

  for (auto * page : {
       ui.general_tab,
       ui.radio_tab,
       ui.audio_tab,
       ui.reporting_tab,
       ui.colors_tab,
       ui.advanced_tab,
       ui.alerts_tab,
       ui.filters_tab,
       })
    {
      ui.configuration_tabs->setCurrentWidget (page);
      auto * scroll_area = findPageScrollArea (page);
      // the preferred size is the one of the pages as designed; the narrowest arrangement of
      // every page tells how narrow the window may become
      auto * arranger = arrangerOf (scroll_area);
      int narrowest = -1;
      if (arranger)
        {
          arranger->forget ();
          narrowest = arranger->narrowestWidth ();
          arranger->arrange (0);
        }
      dialog.layout ()->activate ();
      auto const chrome_size = dialog.size () - scroll_area->viewport ()->size ();
      auto const page_size = scroll_area->widget ()->minimumSizeHint () + chrome_size;
      auto const bar_width = scroll_area->verticalScrollBar ()->sizeHint ().width ();
      required_size.setWidth (qMax (required_size.width (), page_size.width () + bar_width));
      least_width = qMax (least_width, (narrowest < 0 ? page_size.width () - chrome_size.width ()
                                        : narrowest) + chrome_size.width () + bar_width);
      page_geometries.push_back ({scroll_area, chrome_size});
    }

  int tallest_page = 0;
  int next_tallest_page = 0;
  for (auto const& page : page_geometries)
    {
      auto * content = page.scrollArea->widget ();
      auto const minimum_size = content->minimumSizeHint ();
      auto const content_width = qMax (minimum_size.width (), required_size.width ()
        - page.chromeSize.width () - page.scrollArea->verticalScrollBar ()->sizeHint ().width ());
      auto const page_height = qMax (minimum_size.height (), content->hasHeightForWidth ()
        ? content->heightForWidth (content_width) : minimum_size.height ()) + page.chromeSize.height ();
      if (page_height > tallest_page)
        {
          next_tallest_page = tallest_page;
          tallest_page = page_height;
        }
      else
        {
          next_tallest_page = qMax (next_tallest_page, page_height);
        }
    }

  ui.configuration_tabs->setCurrentWidget (selected_page);
  // The tallest page can scroll without making every other tab waste that height.
  required_size.setHeight (qMax (required_size.height (), next_tallest_page));
  dialog.setProperty (least_width_property, qMin (least_width, required_size.width ()));
  for (auto const& page : page_geometries)
    {
      if (auto * arranger = arrangerOf (page.scrollArea))
        {
          arranger->fitLater ();        // for the width the window really has
        }
    }
  return required_size;
}

int SettingsDialogLayout::leastWindowWidth (QDialog const& dialog)
{
  auto const width = dialog.property (least_width_property);
  return width.isValid () ? width.toInt () : dialog.minimumSizeHint ().width ();
}

int SettingsDialogLayout::arrangement (QWidget * page)
{
  auto * arranger = arrangerOf (findPageScrollArea (page));
  return arranger ? arranger->level () : 0;
}

int SettingsDialogLayout::arrangements (QWidget * page)
{
  auto * arranger = arrangerOf (findPageScrollArea (page));
  return arranger ? arranger->levels () : 1;
}

QList<QWidget *> SettingsDialogLayout::focusOrder (QList<QWidget *> const& stops)
{
  for (auto * stop : stops)
    {
      for (auto * widget = stop ? stop->parentWidget () : nullptr; widget;
           widget = widget->parentWidget ())
        {
          auto * area = qobject_cast<QScrollArea *> (widget);
          if (area && area->property (scroll_area_marker).toBool ())
            {
              auto * arranger = arrangerOf (area);
              return arranger ? arranger->focusOrder (stops) : stops;
            }
        }
    }
  return stops;
}

QSize SettingsDialogLayout::boundedWindowSize (QSize requested, QSize available,
                                               QMargins frame_margins)
{
  available.rwidth () -= frame_margins.left () + frame_margins.right ();
  available.rheight () -= frame_margins.top () + frame_margins.bottom ();
  available.setWidth (qMax (1, available.width ()));
  available.setHeight (qMax (1, available.height ()));
  return requested.boundedTo (available);
}
