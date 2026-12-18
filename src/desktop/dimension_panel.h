#pragma once
#include "dimension_pane.h"
#include "parameter_row.h"
#include <QPointer>
#include <QVector>

class QLabel;
class QScrollArea;
class QToolButton;
class QFrame;
class QVBoxLayout;

namespace pf::ui
{
QToolButton* makePanelArrow(QWidget* parent, const QString& name, const QString& hint,
                            Qt::ArrowType direction = Qt::LeftArrow);
class DimensionPanel : public QWidget
{
    Q_OBJECT
  public:
    static constexpr int ListWidth = 288;
    explicit DimensionPanel(QWidget* page);
    void useCardLayout(bool stacked, int tabHeight);
    const QVector<ParameterRow*>& rows() const
    {
        return fields;
    }
    DimensionPane* editor() const
    {
        return qobject_cast<DimensionPane*>(expanded.data());
    }
    ParameterRow* editingRow() const
    {
        return activeRow;
    }
    ParameterRow* row(const QString& key) const;
    ParameterRow* addRow(const Field&);
    void clearRows();
    void focusRow(ParameterRow*, Qt::FocusReason = Qt::OtherFocusReason);
    void showEditor(ParameterRow*, const Dimension&, const Parameters&);
    void expandRow(ParameterRow*, QWidget*);
    void closeEditor(bool restoreFocus = true);
    void dismissEditor() { closeEditor(false); }
  Q_SIGNALS:
    void activeDimensionChanged(const QString& key);
    void editRequested(const QString& key);
    void numberEdited(const QString& key, const QString& text);
    void designationEdited(const QString& key, const QString& designation);
    void editorOpened();
    void visibilityRequested(bool visible);

  protected:
    QLabel* problemLabel;
    void hideEvent(QHideEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

  private:
    QVector<ParameterRow*> fields;
    QWidget* title;
    QScrollArea* scroll;
    QWidget* selectionMarker = nullptr;
    QPointer<ParameterRow> hoveredRow;
    QPoint hoverPosition{-1, -1};
    QVBoxLayout* form;
    QFrame* editorCard;
    QVBoxLayout* editorLayout;
    QPointer<QWidget> expanded;
    ParameterRow* activeRow = nullptr;
    void removeEditor();
    bool moveToNeighbour(bool forward);
    void updateSelectionMarker();
    void revealHeader(ParameterRow*);
};
} // namespace pf::ui
