#pragma once
#include "core/turning_profile.h"
#include "dimension_panel.h"
#include <QMap>

namespace pf::ui
{
class ProfileDimensions final : public DimensionPanel
{
    Q_OBJECT
  public:
    explicit ProfileDimensions(QWidget* page);
    void setProfile(const TurningProfile&);
    void openSize(const QString& id, bool diameter, const QString& field = "nominal");
    void editNominal(const QString& id, bool diameter, const QString& text);
    void clearDrafts();
    void showChamferProblem(const QString& message);
    void setDraft(const QString& key, const QString& text, bool invalid);
    bool hasDrafts() const
    {
        return !drafts.isEmpty();
    }
  Q_SIGNALS:
    void selectedSizeChanged(const QString& id, bool diameter);
    void lengthRequested(const QString& key, const QString& derivedBore);
    void chamferEdited(const QString& id, pf::Chamfer value);
    void arcSizeEdited(const QString& key, double value);
    void sizeEdited(const QString& id, bool diameter, pf::ProfileSize value);
    void draftChanged(const QString& key, const QString& text, const QString& message);
    void renameRequested(ParameterRow* row, const QString& id);
    void surfaceRenamed(const QString& id, const QString& name);

  private:
    struct Measure
    {
        QString key, surface, caption, symbol;
        ProfileSize size;
        bool diameter = false, internal = false, calculated = false, arcSize = false;
        Chamfer chamfer{};
        bool edge() const { return arcSize || chamfer.present(); }
    };
    QVector<Measure> measures;
    QMap<QString, QString> drafts;
    const Measure* measure(const QString& key) const;
    void editMeasure(const QString& key);
    void commitChamfer(const Measure& measure, QString text);
    void editNumber(const QString& field, const QString& text);
    void updateNumber(Measure measure, const QString& field, const QString& text);
    void editGrade(const QString& grade);
    void refreshRow(ParameterRow*, const Measure&);
    void removeDraft(const QString& key);
};
} // namespace pf::ui
