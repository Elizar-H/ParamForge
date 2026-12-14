#pragma once
#include "core/model.h"
#include <QWidget>
class QLabel;
class QTableWidget;
namespace pf::ui
{
class TrajectoryFilters;
class TrajectoryCanvas;
class SetupSelector;

// A filtered view of the generated NC blocks. Never produce a second path
// from the editable parameters while a new generation is pending.
class CutPreview final : public QWidget
{
    Q_OBJECT
  public:
    explicit CutPreview(QWidget* parent);
    void setProject(const Project*, const QString& error);
    void selectSurfaces(const QStringList& ids);
    void selectBlock(const QString& setup, int line);
    void resetView();
    QWidget* passList() const;
    bool hasError() const { return !message.isEmpty(); }
  Q_SIGNALS:
    void problemRequested();
    void surfacePicked(const QString& surface);
    void programRequested(const QString& setup, const QString& surface, int line);

  protected:
    void showEvent(QShowEvent*) override;
    void changeEvent(QEvent*) override;

  private:
    QVector<Program> programs;
    Parameters params;
    QStringList surfaces;
    QString setupId, message;
    TrajectoryCanvas* path;
    SetupSelector* setups;
    QTableWidget* pass;
    bool pending = false;
    void selectAllPasses();
    void openPass(int row);
    void openBlock(int line);
    TrajectoryFilters* filters;
    class Summary;
    Summary* summary;
    QLabel* notice;
    QWidget* controls;
    int passLabelWidth = 0;
    void arrangePassRows(int width, bool newPasses);
    void refresh(int block = 0);
    void showPasses(const Program& program, int requestedBlock);
};
} // namespace pf::ui
