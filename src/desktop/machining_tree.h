#pragma once
#include "core/model.h"
#include <QTreeWidget>

namespace pf::ui
{
// Only the programs that have NC moves belong in this view. The route card may
// also contain manual operations without a corresponding toolpath.
class MachiningTree final : public QTreeWidget
{
    Q_OBJECT
  public:
    explicit MachiningTree(QWidget* parent);
    void rebuild(const Project&, int setup);
    int overviewWidth() const { return titleWidth; }
    enum class Focus { Pass, Transition };
    void follow(int setup, const QSet<QString>& selection, int frame, Focus focus = Focus::Pass);
    void revealCurrent();
    bool fullyExpanded() const;
    bool speedSelected() const;
    void setAllExpanded(bool expand);

  Q_SIGNALS:
    void editRequested();
    void branchChosen(int setup, int row, const QSet<int>& blocks, const QSet<QString>& group);

  protected:
    void mousePressEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void changeEvent(QEvent*) override;

  private:
    bool onValue(QPoint position) const;
    QVector<QVector<Transition>> steps;
    int titleWidth = 0;
    void measureTitles();
    void addPasses(QTreeWidgetItem* parent);
    void followPass(QTreeWidgetItem* pass);
    QPersistentModelIndex openedStep, openedGroup;
    bool navigating = false;
    bool followingFrame = false;
    bool chosenOnPress = false;
};
} // namespace pf::ui
