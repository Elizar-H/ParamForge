#pragma once
#include <QTableWidget>
#include <QPointer>

class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

namespace pf { struct Project; struct TurningProfile; }
namespace pf::ui
{
enum class PathStage;
class ProfileLengthEditor;
// Inspecting a group previews the change. Only Apply replaces its tools.
class ToolAssignments final : public QWidget
{
    Q_OBJECT
  public:
    struct Row
    {
        QString id, setup, surface, diameter, length, previous;
        bool calculated = false;
        enum class Scope { Single, Both, RoughOnly } scope = Scope::Single;
        QString limit, issue;
        enum class Problem { Depth, Diameter, Groove, Opening } problem = Problem::Depth;
        bool operator==(const Row&) const = default;
    };
    explicit ToolAssignments(QWidget* parent);
    void setRows(const QString& tool, int number, const QList<Row>& uses, const QList<Row>& targets, const QStringList& current);
    void compare(const QString& caption, const QList<Row>& targets, const QString& valueHeader, bool showIssue = true);
    void setProject(const Project*);
    QStringList additionalEdges(const QStringList& tools, const QStringList& surfaces) const;
    QStringList programsFor(const QString& tool) const;
    QStringList preview() const;
    bool pickSurface(const QString& id, Qt::KeyboardModifiers modifiers);
    void adjustLength(const TurningProfile& profile, const QString& id);
    void setDraft(const QString& key, const QString& text, bool invalid);
    void clearDrafts();
    void commitEditor();
    void addDrillingControls(QPushButton* assign, QPushButton* settings);
    void showDrillingControls(bool show);

  Q_SIGNALS:
    void surfacesSelected(const QStringList& ids);
    void nameEdited(const QString& id, const QString& name);
    void nominalEdited(const QString& id, bool diameter, const QString& text);
    void lengthRequested(const QString& id);
    void programRequested(const QString& setup, const QString& surface, int line);
    void previewChanged();
    void assignmentRequested(const QStringList& ids);
    void catalogRequested(const QString& id);

  private:
    QLabel* title;
    QPushButton *all, *change, *apply;
    QTableWidget* table;
    QString toolId, toolNumber;
    QWidget* drillingControls = nullptr;
    QString comparison, comparisonColumn;
    bool showIssueInTitle = true;
    struct Frame
    {
        QString setup, step, title;
        int line;
        PathStage stage;
        bool finishesShoulder, chamfer, flipped;
        bool operator==(const Frame&) const = default;
    };
    QHash<QString, QHash<QString, QList<Frame>>> references; // Tool ID, then surface ID.
    QList<Row> assigned, available;
    QWidget* frameLinks(int row, const QString& surface, const QList<Frame>&);
    QStringList selected;
    QStringList selectedIds() const;
    bool assigning = false;
    bool stacked = false;
    QHash<QString, QString> drafts;
    QPointer<QLineEdit> input;
    ProfileLengthEditor* lengthEditor = nullptr;
    QString editing;
    int editColumn = -1;
    bool eventFilter(QObject*, QEvent*) override;
    void startEdit(int row, int column);
    void positionEditor();
    void cancelEditor();
    void markDrafts(int row);
    void changeEvent(QEvent*) override;
    void populate(const QStringList& targets = {});
    void fitHeights();
    void updateActions();
};

// Only the selected row owns live editors. All other rows are ordinary, inexpensive table items.
class ToolTable final : public QTableWidget
{
  public:
    explicit ToolTable(QWidget* parent);
    QSize sizeHint() const override { return {260, minimumHeight()}; }
    void showEditors(int row, const QList<QWidget*>& editors);
    void fitRows();
    void focusCell(int column);

  protected:
    // Qt's default edit() focuses an open persistent editor even with NoEditTriggers.
    // focusCell() is the single entry point for double click, F2 and Enter.
    bool edit(const QModelIndex&, EditTrigger, QEvent*) override { return false; }
    QItemSelectionModel::SelectionFlags selectionCommand(const QModelIndex&, const QEvent*) const override;
    void changeEvent(QEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

  private:
    class Delegate;
    Delegate* delegate;
    int editedRow = -1;
    void fitProgramColumn();
    void fitHeights();
};
} // namespace pf::ui
