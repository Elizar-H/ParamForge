#pragma once
#include <QTimer>
#include <QWidget>

class QToolButton;

namespace pf::ui
{
// A review clock. Its interval is independent of the spindle and feed settings.
class NcPlayback final : public QWidget
{
    Q_OBJECT
  public:
    explicit NcPlayback(QWidget*);
    void pause();
    bool playing() const { return timer.isActive(); }

  Q_SIGNALS:
    void stepRequested(bool forward);
    void stopped();

  protected:
    void hideEvent(QHideEvent*) override;
  private:
    QToolButton* play;
    QTimer timer;
};
} // namespace pf::ui
