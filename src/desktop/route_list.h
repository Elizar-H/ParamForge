#pragma once
#include "core/turning_profile.h"
#include <QListWidget>

namespace pf::ui
{
QString spindleHint(const TurningProfile&, const Transition&, double limit);

class RouteList final : public QListWidget
{
    Q_OBJECT
  public:
    enum class Order { Program, Operation, Tool };
    explicit RouteList(QWidget* parent);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    QWidget* createHeader(QWidget* parent);
    void setRoute(const TurningProfile&, const QString& selected, const QHash<QString, SplitBore>&, bool drill,
                  const Parameters&, const QStringList& group);
    void setProject(const Project*);
    QStringList selectedSurfaces() const;
    Order order() const { return sortBy; }
    bool descending() const { return reversed; }
    void sortRows(Order);
  Q_SIGNALS:
    void editFeed(bool finish);
    void editRpm();
    void orderChanged();

  protected:
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

  private:
    struct Speeds
    {
        int low = 0, high = 0;
        QStringList details;
    };
    QHash<QString, Speeds> speeds;
    Order sortBy = Order::Program;
    bool reversed = false;
    int groupCell = -1;
    int fieldAt(QPoint position) const;
    void updateSpeeds();
};
} // namespace pf::ui
