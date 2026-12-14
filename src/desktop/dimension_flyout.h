#pragma once
#include <QFrame>
#include <QPointer>

namespace pf::ui
{
class DimensionFlyout final : public QFrame
{
    Q_OBJECT
  public:
    explicit DimensionFlyout(QWidget* owner);
    void openAt(QWidget* button, int width, bool dismissOutside = true);
    void reposition();
  Q_SIGNALS:
    void dismissed();
  protected:
    bool eventFilter(QObject*, QEvent*) override;
    void hideEvent(QHideEvent*) override;
  private:
    QPointer<QWidget> anchor;
    int preferredWidth = 0;
    bool closeOutside = true;
};
}
