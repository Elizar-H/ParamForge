#pragma once
#include "core/turning_profile.h"
#include <QFrame>
class QLineEdit;
class QComboBox;
class QLabel;
class QPushButton;
class QToolButton;
namespace pf::ui
{
class DimensionFlyout;
class ProfileLengthEditor final : public QFrame
{
    Q_OBJECT
  public:
    explicit ProfileLengthEditor(QWidget* parent);
    void open(const TurningProfile&, const QString& derivedBore = {});
    bool adjustsBore() const
    {
        return !derived.isEmpty() && base.inner.size() > 1;
    }
    void selectLand(const QString& id);
  Q_SIGNALS:
    void committed(const QString& id, double length);
    void dismissed();
    void pickingChanged(bool open);

  private:
    TurningProfile base;
    QString derived;
    QLabel* relation;
    DimensionFlyout* picker;
    QToolButton* choose;
    QLineEdit* target;
    QComboBox* lands;
    QLabel* preview;
    QPushButton* apply;
    double proposedLength = 0;
    void updatePreview();
    void showPicker();
};
} // namespace pf::ui
