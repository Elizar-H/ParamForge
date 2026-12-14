#pragma once
#include "core/model.h"
#include <QPointF>
#include <QWidget>

class QHBoxLayout;
class QLabel;
class QLineEdit;

namespace pf::ui
{
class NumericEdit;
class ChoiceList;
class DimensionButton;

class ParameterRow final : public QWidget
{
    Q_OBJECT
  public:
    explicit ParameterRow(const Field& field, bool dimension, QWidget* parent = nullptr);
    QString key;
    NumericEdit* input = nullptr;
    ChoiceList* choices = nullptr;
    DimensionButton* dimensionValue = nullptr;
    void setParameters(const Parameters&);
    void setError(bool);
    void useAsToolCell();
    void setCaption(const QString&, const QString& notation = {});
    int dimensionHeaderHeight() const;
    void setDimensionEditor(QWidget* editor);
    void removeDimensionEditor(QWidget* editor);
    void beginRename(const QString& name);
  Q_SIGNALS:
    void edited(const QString& key, const QString& text);
    void dimensionRequested(const QString& key);
    void replaceRequested(const QString& key, const QString& text);
    void activated(const QString& key);
    void nameEdited(const QString& name);

  protected:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void focusInEvent(QFocusEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

  private:
    bool erroneous = false;
    bool textValue = false;
    bool dimensionPressed = false;
    QPointF dimensionDown;
    QWidget* caption = nullptr;
    QString captionText;
    QLabel* label;
    QLabel* symbol = nullptr;
    QLineEdit* nameEdit = nullptr;
    void updateCaption();
    void sizeNumberInput();
    void finishRename(bool commit, bool restoreFocus);
};
} // namespace pf::ui
