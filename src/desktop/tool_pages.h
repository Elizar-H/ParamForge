#pragma once
#include "profile_tools.h"
#include <QWidget>

class QTreeWidget;
class QToolButton;
class QStackedLayout;
class QLabel;

namespace pf::ui
{
struct ToolLabel
{
    QString id, name;
    ToolKind kind;
    int corrector;
};
QHash<QString, ToolLabel> toolLabels(const Parameters&);

// The project owns its tool copies. The library only provides templates.
class ToolPages final : public QWidget
{
    Q_OBJECT
  public:
    ToolPages(QWidget* editor, QWidget* parent, QWidget* library);
    void showEditor();
    void showCatalog();
    void restoreCatalog(QWidget* catalog);
    bool browsing() const;
  Q_SIGNALS:
    void browsingChanged();
  private:
    QToolButton *list, *catalogTab;
};

// In the fixed-role sleeve editor, show actual NC references below the three roles.
class ProgramTools final : public QWidget
{
    Q_OBJECT
  public:
    explicit ProgramTools(QWidget* parent);
    void setProject(const Project*, bool errors);
    void selectUse(const QString& toolId, const QString& surface);

  Q_SIGNALS:
    void useSelected(const QString& id, const QString& surface, const QString& setup);
    void programRequested(const QString& setup, const QString& surface, int line);

  private:
    QTreeWidget* tree;
    QStackedLayout* results;
    QLabel* notice;
    QVector<Program> programs;
    QHash<QString, ToolLabel> labels;
    QString selection, surface;
    QStringList phase;
    void refresh();
    void openTransition();
};
} // namespace pf::ui
