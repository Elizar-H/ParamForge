#pragma once
#include "controls.h"
#include "parameter_row.h"
#include "setup_drawing.h"
#include <QCheckBox>
#include <QListWidget>
#include <QMap>
#include <QStackedWidget>
#include <algorithm>

namespace pf::ui
{
class ToolSketch;
class ProgramTools;
class ProcessDiagram final : public QWidget
{
    Q_OBJECT
  public:
    explicit ProcessDiagram(QWidget* parent);
    QRect drawingRect() const;
    QSize sizeHint() const override
    {
        return {600, 430};
    }
    int heightForWidth(int width) const override
    {
        return std::max(qRound(width * .72), 300);
    }
    void setParameters(const Parameters&);
    void setSetup(int);
    void resetView()
    {
        viewport.reset();
        update();
    }
    void highlight(const QString&);
    QString highlightedField() const
    {
        return focusedKey;
    }

  protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;

  private:
    Parameters parameters;
    int setupIndex = 0;
    QString focusedKey;
    std::optional<SetupMapping> viewport;
};
class ProcessView final : public QWidget
{
    Q_OBJECT
  public:
    explicit ProcessView(QWidget* parent = nullptr);
    enum Section
    {
        Preparation,
        Tooling,
        Regimes,
        Metadata
    };
    void setParameters(const Parameters&);
    void setErrors(const QVector<Error>&);
    void focusField(const QString&);
    void setSection(int index);
    int sectionIndex() const;
    int sectionForField(const QString& key) const { return fieldSections.value(key, Preparation); }
    QWidget* takeMetadataPage();
    QVector<ParameterRow*> rows;
    QToolButton* resetStock;
    SetupSelector* setupChoice;
    ProgramTools* programTools = nullptr;
    ProcessDiagram* diagram;
  Q_SIGNALS:
    void valueEdited(const QString&, const QString&);
    void stockResetRequested();

  protected:
    bool eventFilter(QObject*, QEvent*) override;

  private:
    QStackedWidget* pages;
    QCheckBox* simulationBlank;
    QMap<QString, QCheckBox*> stockModes;
    QListWidget* secondFixture;
    QWidget* fixtureParameters = nullptr;
    QWidget* boringToolCard = nullptr;
    QWidget* partingParameters = nullptr;
    ToolSketch* boringSketch = nullptr;
    Parameters parameters;
    QMap<QString, int> fieldSections;
    QString focusedField;
    QVector<QVector<ParameterRow*>> pageRows;
    void updateContext();
};
} // namespace pf::ui
