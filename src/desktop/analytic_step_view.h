#pragma once

#include <QWidget>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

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
    bool showVerifiedDraft(const compute::MeridianProfile& edited, std::string_view edgeId, double radius);
    struct RadiusEdit { std::string edgeId; double radius; };
    std::optional<RadiusEdit> radiusEdit() const;
    const compute::MeridianProfile* displayedProfile() const;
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
