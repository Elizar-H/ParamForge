#pragma once
#include "core/turning_profile.h"
#include <QWidget>

class QTreeWidget;
class QLabel;

namespace pf::ui
{
class ProfileChamferList final : public QWidget
{
    Q_OBJECT
  public:
    explicit ProfileChamferList(QWidget* parent);
    void setProfile(const TurningProfile&);
    bool hasEdges() const;
    QString selectEdge(const QString& id);
    void showProblem(const QString& message);

  Q_SIGNALS:
    void edgeSelected(const QString& id);
    void sizeEdited(const QString& id, Chamfer value);
    void dimensionsRequested();

  private:
    QTreeWidget* edges;
    QLabel* problem;
};
}
