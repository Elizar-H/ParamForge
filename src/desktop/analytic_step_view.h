#pragma once

#include <QWidget>
#include <memory>

namespace pf::compute
{
class MeridianProfile;
}

namespace pf::ui
{
// A verified CAD meridian is inspectable, never an editable PartFile or a
// machining model. This view has no connection to project/NC operations.
class AnalyticStepView final : public QWidget
{
  public:
    explicit AnalyticStepView(QWidget* parent = nullptr);
    ~AnalyticStepView() override;
    bool setProfile(const compute::MeridianProfile&);
    void clear();
    QSize sizeHint() const override;

  protected:
    void showEvent(QShowEvent*) override;

  private:
    struct State;
    std::unique_ptr<State> d;
    void showRevolution(bool);
    void checkRevolution();
    void applyRadius();
    void restoreRadius();
    bool showRadiusGeometry(const compute::MeridianProfile&, double radius);
    void showRadiusFeedback(const QString& issue = {});
};
} // namespace pf::ui
