#pragma once
#include "drawing.h"
#include <QComboBox>
#include <QPushButton>
#include <QSizeGrip>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QToolButton>

class QStackedWidget;
namespace pf { class Parameters; }

namespace pf::ui
{
inline constexpr int PanelInset = 8;
inline constexpr int ToolbarGroupGap = 10;
inline constexpr int ContentSideInset = 14;
inline constexpr int SidebarControlInset = 4;
inline constexpr int SidebarControlSize = 26;
inline constexpr int SidebarRailWidth = 40;
inline constexpr int SidebarIconInset = (SidebarRailWidth - SidebarControlSize) / 2;
inline constexpr int SidebarBandHeight = SidebarControlSize + 2 * SidebarControlInset;

void addPanelDivider(QWidget* panel, Qt::Edge edge, bool lightThemeOnly = false);
QString toolCorrectorHint();

class Splitter final : public QSplitter
{
    Q_OBJECT
  public:
    explicit Splitter(QWidget* parent = nullptr);
    explicit Splitter(Qt::Orientation, QWidget* parent = nullptr);
    void setInitialSizes(const QList<int>&);
    void setSnapPosition(int position) { snapPosition = position; }
    int initialHandlePosition();
    void setCanvasSide(Qt::Edge side) { canvas = side; }
    Qt::Edges canvasSide() const { return canvas; }

  protected:
    QSplitterHandle* createHandle() override;

  private:
    int firstPaneSize = 0, initialSpan = 0;
    int snapPosition = -1;
    Qt::Edges canvas;
};

class ElidedButton : public QPushButton
{
  public:
    using QPushButton::QPushButton;
    Qt::TextElideMode elideMode = Qt::ElideRight;

  protected:
    void paintEvent(QPaintEvent*) override;
};

class StatusButton final : public QPushButton
{
  public:
    StatusButton(const QString& text, QWidget* parent);
  protected:
    void paintEvent(QPaintEvent*) override;
    void nextCheckState() override {}
};

class Part3D;
class FitButton final : public QToolButton
{
  public:
    explicit FitButton(QWidget* parent);
    QSize sizeHint() const override;
    bool selectionOnly = false;
  protected:
    void paintEvent(QPaintEvent*) override;
};
QMenu* modelViewOptions(const QString& prefix, Part3D* model, QWidget* parent);
QToolButton* viewModeButton(QWidget* parent, QMenu* options = nullptr);

class DrawingToolbar final : public QWidget
{
    Q_OBJECT
  public:
    template<class Sheet>
    DrawingToolbar(const QString& prefix, Sheet* drawing, Part3D* model, QWidget* parent)
        : DrawingToolbar(prefix, model, parent)
    {
        drawing->setToolbarSize(size());
        drawing->setDimensionMode(dimensionMode());
        connect(this, &DrawingToolbar::dimensionModeChanged, drawing, &Sheet::setDimensionMode);
        connect(fit, &QToolButton::clicked, drawing, [this, drawing] {
            if (flat->isChecked())
            {
                drawing->fitDimensions();
                drawing->setFocus();
            }
        });
        connect(this, &DrawingToolbar::sizeChanged, drawing, &Sheet::setToolbarSize);
        // Sheet layout is computed while painting. Apply the result outside paintEvent.
        connect(drawing, &Sheet::fitAvailabilityChanged, this, [this](bool needed) {
            if (fitNeeded != needed)
            {
                fitNeeded = needed;
                updateButtonWidths();
            }
        }, Qt::QueuedConnection);
    }
    void selectMode(int index);
    void revealInterior(bool enabled);
    void setDimensionOptions(bool hasDeviations, bool available = true);
  Q_SIGNALS:
    void modeChanged(int index);
    void tolerancesChanged(bool);
    void dimensionModeChanged(DimensionMode);
    void sizeChanged(QSize size);

  protected:
    bool eventFilter(QObject*, QEvent*) override;
    void resizeEvent(QResizeEvent*) override;

  private:
    DrawingToolbar(const QString& prefix, Part3D* model, QWidget* parent);
    QToolButton *flat = nullptr, *solid = nullptr;
    QToolButton *deviations, *fit;
    QMenu *flatOptions, *solidOptions;
    DimensionMode dimensionMode() const;
    QAction *tolerances, *section;
    bool manualSection = false;
    bool drawingAvailable = true;
    bool fitNeeded = false;
    void updateButtonWidths();
};
class ResizeGrip final : public QSizeGrip
{
    Q_OBJECT
  public:
    explicit ResizeGrip(QWidget* parent = nullptr);

  protected:
    void paintEvent(QPaintEvent*) override;
    bool event(QEvent*) override;
};

class PopupArrow;
class MenuButton final : public QPushButton
{
  public:
    enum Mode { CloseOnChoice, KeepOpen };
    MenuButton(const QString& text, QWidget* parent, Mode mode = CloseOnChoice);
  protected:
    void paintEvent(QPaintEvent*) override;
  private:
    PopupArrow* indicator;
};

QToolButton* disclosureButton(QWidget* parent, QWidget* popup);

class ChoiceList : public QComboBox
{
    Q_OBJECT
  public:
    static constexpr int CompactLabelRole = Qt::UserRole + 10;
    explicit ChoiceList(QWidget* parent = nullptr);
    virtual QWidget* popupWidget() const;
    void showPopup() override;
    void hidePopup() override;

  protected:
    void initStyleOption(QStyleOptionComboBox*) const override;
    void paintEvent(QPaintEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void watchPopup(QWidget* popup);

  private:
    PopupArrow* indicator;
};

class SelectionButton : public QToolButton
{
  public:
    explicit SelectionButton(QWidget* parent = nullptr) : QToolButton(parent)
    {
        setCheckable(true);
        setProperty("flatSelection", true);
    }
    QSize sizeHint() const override;

  protected:
    void initStyleOption(QStyleOptionToolButton*) const override;
    void paintEvent(QPaintEvent*) override;
};

class SetupSelector final : public QWidget
{
    Q_OBJECT
  public:
    explicit SetupSelector(QWidget* parent);
    void setOperationNumbers(const Parameters&);
    QSize minimumSizeHint() const override;
    QSize sizeHint() const override;
    int currentIndex() const { return buttons[1]->isChecked() ? 1 : 0; }
    QToolButton* button(int index) const { return buttons[index]; }
    void setCurrentIndex(int index);
  Q_SIGNALS:
    void currentIndexChanged(int index);
  private:
    QToolButton* buttons[2]{};
};
class DimensionButton final : public SelectionButton
{
  public:
    using SelectionButton::SelectionButton;
    QSize sizeHint() const override;
    void setValue(const QString& nominal, double lower, double upper, const QString& grade);
    void setNominalText(const QString&);

  protected:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    // The open editor owns the selection, including when a drawing label opens it.
    void nextCheckState() override {}

  private:
    double lo = 0, hi = 0;
    QString nominal;
};

class ItemDelegate : public QStyledItemDelegate
{
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter*, const QStyleOptionViewItem&, const QModelIndex&) const override;

  protected:
    static void paintKeyboardFocus(QPainter*, const QStyleOptionViewItem&, const QRect&);
};
} // namespace pf::ui
