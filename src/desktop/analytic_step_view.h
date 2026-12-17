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
// Exact CAD preview and local radius edit. Machining consumes a separately
// verified input snapshot, not the pixels or a view-specific toolpath.
class AnalyticStepView final : public QWidget
{
    Q_OBJECT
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

  Q_SIGNALS:
    void geometryChanged();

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
