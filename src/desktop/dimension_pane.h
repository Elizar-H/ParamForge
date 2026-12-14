#pragma once
#include "core/model.h"
#include <QFrame>

class QHBoxLayout;
class QToolButton;
class QTableWidget;
class QTableWidgetItem;

namespace pf::ui
{
class NumericEdit;
class DimensionFlyout;

class DimensionPane final : public QFrame
{
    Q_OBJECT
  public:
    explicit DimensionPane(const Dimension&, const Parameters&, QWidget* parent = nullptr);
    QToolButton* toleranceToggle;
    void focusField(NumericEdit* field);
    void setParameters(const Parameters&);
    void setDraftText(const QString& key, const QString& text);
    QTableWidget* standards;
    NumericEdit* lower;
    NumericEdit* upper;
    NumericEdit* nominal;
  Q_SIGNALS:
    void designationEdited(const QString& key, const QString& designation);
    void numberEdited(const QString& key, const QString& text);
    void closeRequested();

  protected:
    bool eventFilter(QObject*, QEvent*) override;

  private:
    Dimension descriptor;
    DimensionFlyout* details;
    QString currentGrade, originalGrade;
    void refreshGrades(const Parameters&);
    void chooseStandard(QTableWidgetItem*);
};
} // namespace pf::ui
