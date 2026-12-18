#pragma once
#include "controls.h"
#include "profile_tools.h"
#include <QWidget>
class QComboBox;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QTableWidget;

namespace pf::ui
{
class ToolSketch;
// Project items are the only choices available through arrow keys. Creating
// or copying a tool always takes an explicit menu action.
class ToolChoice final : public ChoiceList
{
  public:
    explicit ToolChoice(QWidget* parent);
    QWidget* popupWidget() const override;
    void showPopup() override;
    void hidePopup() override;
    void addProjectItem(int row, bool selected);
    QMenu* menu;

  protected:
    void keyPressEvent(QKeyEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

  private:
    quint64 closingPress = 0;
};

class ToolCatalog final : public QWidget
{
    Q_OBJECT
  public:
    enum class Purpose { Project, Library, Replacement };
    explicit ToolCatalog(QWidget* parent, Purpose purpose = Purpose::Project, QPushButton* dialogAction = nullptr);
    static void manage(QWidget* parent, const QList<ProfileTool>& project);
    void setProjectTools(const QList<ProfileTool>&);
    QWidget* createPreview(QWidget* parent);
    void reload();
    const ProfileTool* currentTool() const;
    void browse(int typeIndex);
    bool contains(const ProfileTool&) const;
    void saveFromProject(const ProfileTool& tool) { editTool(&tool); }
    void createForProject(int typeIndex) { editTool(nullptr, false, typeIndex); }
    void beginSelection(ToolKind kind, const QString& surface);
    void endSelection();
    void setConstraint(const QString& issue, const QString& context = {});
    void setDrillDefault(double value) { drillDefault = value; }
  Q_SIGNALS:
    void copyRequested(const ProfileTool&);
    void selectionChanged();
    void cancelRequested();
  private:
    const Purpose purpose;
    QList<ProfileTool> tools, projectTools;
    std::optional<ProfileTool> holderDraft;
    QTableWidget* rows;
    QLineEdit* search;
    QComboBox* filter;
    QLabel *selectionInfo, *matches;
    ToolSketch* preview = nullptr;
    ToolSketch* sketch;
    QPushButton *add, *create = nullptr, *remove = nullptr, *cancel;
    QLabel *target, *warning, *empty;
    double drillDefault = 10;
    struct BrowseState
    {
        int type;
        QString query, selected;
        int scroll;
    };
    std::optional<BrowseState> saved;
    void editTool(const ProfileTool* source = nullptr, bool update = false, int projectType = -1);
    void selectEntry(const QString& id, ToolKind kind);
    void updateRemoval();
    void restoreExample();
    bool writeTemplate(const ProfileTool& tool, const QString& replace = {});
    void fitColumns();
    bool eventFilter(QObject*, QEvent*) override;
    void changeEvent(QEvent*) override;
    void showBrowseHeading();
    void refill(const QString& select = {});
    void refresh();
    void showTool(int row);
    void removePersonal();
};
} // namespace pf::ui
