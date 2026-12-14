#pragma once
#include <QVector>
#include <QWidget>

class QGridLayout;
class QBoxLayout;
class QScrollArea;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;

namespace pf::ui
{
class DimensionPanel;
class NavigationSidebar final : public QWidget
{
    Q_OBJECT
  public:
    enum Group { Part, Technology, Programs, Documents };
    explicit NavigationSidebar(QWidget* parent);
    QToolButton *fileButton, *backButton;
    QString returnTitle;
    void setReturnSection(int section);
    QVector<QToolButton*> pageButtons;
    void setDocumentState(bool open, bool editable);
    void setChamfersAvailable(bool available);
    void setCurrent(Group page, int section, DimensionPanel* panel);
    void mountDimensions(DimensionPanel* panel);
    void setCompact(bool);
    QStackedWidget* dimensionHost() const
    {
        return dimensions;
    }
    void closeSizes()
    {
        showDimensions(false);
    }
    bool isCompact() const
    {
        return compact;
    }

  Q_SIGNALS:
    void sectionRequested(Group page, int section);
    void layoutChanged();

  protected:
    void changeEvent(QEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;
    void resizeEvent(QResizeEvent*) override;

  private:
    void arrange();
    void addSection(Group, const QString& text);
    void showDimensions(bool);
    QGridLayout* grid;
    QVector<QWidget*> groupLines;
    QBoxLayout* top;
    QScrollArea* navigation;
    QStackedWidget* dimensions;
    QVBoxLayout* rows;
    QWidget *separator, *edge;
    QToolButton* toggle;
    QVector<QVector<QToolButton*>> sections;
    bool compact = false, dimensionsOpen = false, documentOpen = false, editable = false, hasChamfers = false;
    Group currentPage = Part;
    int currentSection = 0;
};
} // namespace pf::ui
