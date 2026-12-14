#pragma once
#include "core/documentation.h"
#include "core/card_additions.h"
#include <QWidget>

class QLabel;
class QLineEdit;
class QTimer;
class QPoint;
class QPushButton;
class QTableWidget;
class QPlainTextEdit;

namespace pf::ui
{
class CardTextEdit;
class Splitter;
class DocumentationView final : public QWidget
{
    Q_OBJECT
  public:
    explicit DocumentationView(QWidget* parent = nullptr);
    void setDimensionsWidget(QWidget*);
    void setProject(const Project&);
    void clear();
    void commitEdit();
    bool hasDraft() const;
    void setPending(int errorCount = 0);
    void setCard(int index);
  Q_SIGNALS:
    void draftChanged();
    void additionsEdited(const QJsonArray& additions);
    void overrideEdited(const QString& key, const QString& source);
    void dimensionsRequested(const QString& id, bool diameter);
    void surfacesChanged(const QStringList& surfaces);
    void problemsRequested();
    void renameRequested(const QString& surface, const QString& name);
    void overrideReset(const QString& key);
    void overridesReset(const QStringList& keys);

  private:
    CardDocument document;
    Parameters parameters;
    QTableWidget* table = nullptr;
    Splitter *workspace, *preview;
    QWidget* drawing = nullptr;
    QPlainTextEdit* frames;
    QPushButton* showFrames;
    QVector<Program> programs;
    void updatePreview();
    CardTextEdit* editor = nullptr;
    QLabel* previousText = nullptr;
    QWidget* notice;
    QLabel* noticeText;
    QPushButton *showProblems, *insertRow, *moveEarlier, *moveLater;
    QTimer* noticeDelay;
    QPushButton *openSizes, *zoomButton, *review, *resetEdits;
    QLineEdit* zoomInput;
    QTimer* linkTimer = nullptr;
    QString pendingLink, editingKey, baseline, original;
    QPoint linkPosition;
    int editRow = -1, zoom = 100, wheelRemainder = 0;
    bool doubleClicked = false;
    bool current = false;
    QHash<QString, CardBinding> bindings;
    QString card = QStringLiteral("МК");
    const CardRow* selected() const;
    void refreshTable();
    QVector<const CardRow*> positions() const;
    void updateAdditionControls();
    void editAddition(bool editing);
    void moveAddition(int delta);
    void removeAddition();
    void placeAddition(const CardAddition&, const CardRow* after);
    void publishAdditions(const CardAdditions&, const QString& select);
    void beginEdit(int row);
    void finishEdit(bool accept);
    void updateDiff();
    void layoutRows();
    void setZoom(int percent, int anchorY);
    QStringList resettableKeys() const;
    void startZoomEntry();
    void endZoomEntry();
    void resetCard();
    void changeEvent(QEvent*) override;
    void hideEvent(QHideEvent*) override;
    void inspect(const QString& key, const QPoint& screenPosition);
    void renameSurface(const CardBinding&);
    void reviewRow();
    bool eventFilter(QObject*, QEvent*) override;
};
} // namespace pf::ui
