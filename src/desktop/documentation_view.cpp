#include "documentation_view.h"
#include "controls.h"
#include "part_view.h"
#include "profile_section.h"
#include "theme.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QRegularExpressionValidator>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextEdit>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <memory>

namespace pf::ui
{
// Generated fields occupy one character in the editor, including their symbol and units.
class CardTextEdit final : public QTextEdit, public QTextObjectInterface
{
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
    enum
    {
        Object = QTextFormat::UserObject + 1,
        Key = QTextFormat::UserProperty + 1,
        Prefix,
        Suffix
    };
    QHash<QString, CardBinding> bindings;
    QString stable;
    QStringList required;
    bool restoring = false, pressedHere = false;

    QString caption(const QTextFormat& f) const
    {
        const auto it = bindings.constFind(f.stringProperty(Key));
        return f.stringProperty(Prefix) + (it == bindings.cend() ? QString("?") : it->value) + f.stringProperty(Suffix);
    }
    QSizeF intrinsicSize(QTextDocument*, int, const QTextFormat& f) override
    {
        return {double(fontMetrics().horizontalAdvance(caption(f)) + 6), double(fontMetrics().height())};
    }
    void drawObject(QPainter* p, const QRectF& rect, QTextDocument*, int, const QTextFormat& f) override
    {
        p->save();
        p->setFont(font());
        const auto binding = bindings.value(f.stringProperty(Key));
        if (binding.surfaceId.isEmpty())
            p->fillRect(rect, selection());
        p->setPen(ink());
        p->drawText(rect.adjusted(3, 0, -3, 0), Qt::AlignVCenter | Qt::AlignLeft, caption(f));
        p->restore();
    }

    QString serialize(int first, int last, bool values, QStringList* fields = nullptr) const
    {
        QString result;
        for (auto b = document()->findBlock(first); b.isValid() && b.position() <= last; b = b.next())
        {
            if (b.position() > first)
                result += '\n';
            for (auto it = b.begin(); !it.atEnd(); ++it)
            {
                const auto frag = it.fragment();
                const int start = std::max(first, frag.position());
                const int end = std::min(last, frag.position() + frag.length());
                if (start >= end)
                    continue;
                auto text = frag.text().mid(start - frag.position(), end - start);
                const auto f = frag.charFormat();
                if (f.objectType() == Object)
                {
                    const QString token =
                        f.stringProperty(Prefix) + "{{" + f.stringProperty(Key) + "}}" + f.stringProperty(Suffix);
                    if (fields)
                        for (int i = 0; i < text.count(QChar::ObjectReplacementCharacter); ++i)
                            fields->append(token);
                    text.replace(QChar::ObjectReplacementCharacter, values ? caption(f) : token);
                }
                result += text;
            }
        }
        return result;
    }

    bool selectionTouchesField() const
    {
        return textCursor().selectedText().contains(QChar::ObjectReplacementCharacter);
    }
    QString fieldAt(QPoint pos) const
    {
        const int near = cursorForPosition(pos).position();
        for (int index : {near, near - 1})
        {
            if (index < 0 || document()->characterAt(index) != QChar::ObjectReplacementCharacter)
                continue;
            QTextCursor cursor(document());
            cursor.setPosition(index);
            const auto left = cursorRect(cursor);
            cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
            const QRect box(
                left.topLeft(),
                QSize(qCeil(fontMetrics().horizontalAdvance(caption(cursor.charFormat()))) + 6, left.height()));
            if (box.contains(pos))
                return cursor.charFormat().stringProperty(Key);
        }
        return {};
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        const auto cursor = textCursor();
        if ((e->matches(QKeySequence::Cut) || e->matches(QKeySequence::Paste) || e->key() == Qt::Key_Backspace ||
             e->key() == Qt::Key_Delete ||
             (!e->text().isEmpty() && !(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)))) &&
            selectionTouchesField())
            return;
        if (!cursor.hasSelection() &&
            ((e->key() == Qt::Key_Delete &&
              document()->characterAt(cursor.position()) == QChar::ObjectReplacementCharacter) ||
             (e->key() == Qt::Key_Backspace && cursor.position() &&
              document()->characterAt(cursor.position() - 1) == QChar::ObjectReplacementCharacter)))
            return;
        QTextEdit::keyPressEvent(e);
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        pressedHere = e->button() == Qt::LeftButton;
        QTextEdit::mousePressEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        QTextEdit::mouseReleaseEvent(e);
        const auto key = fieldAt(e->position().toPoint());
        if (std::exchange(pressedHere, false) && e->button() == Qt::LeftButton && !textCursor().hasSelection() &&
            !key.isEmpty())
            Q_EMIT inspected(key, e->globalPosition().toPoint());
    }
    void contextMenuEvent(QContextMenuEvent* event) override
    {
        const auto key = fieldAt(event->pos());
        const auto binding = bindings.value(key);
        std::unique_ptr<QMenu> menu(createStandardContextMenu(event->pos()));
        if (!binding.surfaceId.isEmpty())
        {
            menu->addSeparator();
            menu->addAction("Переименовать поверхность…", this, [this, binding] { Q_EMIT rename(binding); });
        }
        menu->exec(event->globalPos());
    }
    QMimeData* createMimeDataFromSelection() const override
    {
        auto* mime = new QMimeData;
        const auto cursor = textCursor();
        mime->setText(serialize(cursor.selectionStart(), cursor.selectionEnd(), true));
        return mime;
    }
    void insertFromMimeData(const QMimeData* mime) override
    {
        if (selectionTouchesField())
            return;
        const auto text = mime->text();
        if (text.contains("{{") || text.contains("}}") || text.contains(QChar::ObjectReplacementCharacter))
            return;
        auto cursor = textCursor();
        cursor.insertText(text, QTextCharFormat{});
        setTextCursor(cursor);
    }

  public:
    explicit CardTextEdit(QWidget* parent) : QTextEdit(parent)
    {
        setAcceptRichText(false);
        setAcceptDrops(false);
        document()->documentLayout()->registerHandler(Object, this);
        connect(this, &QTextEdit::textChanged, this,
                [this]
                {
                    if (restoring)
                        return;
                    QStringList fields;
                    const auto next = serialize(0, document()->characterCount() - 1, false, &fields);
                    QStringList parsed;
                    bool malformed = false;
                    for (const auto& part : cardFragments(next))
                    {
                        if (!part.key.isEmpty())
                            parsed.append(part.source());
                        else if (part.text.contains("{{") || part.text.contains("}}") ||
                                 part.text.contains(QChar::ObjectReplacementCharacter))
                            malformed = true;
                    }
                    if (fields != required || parsed != required || malformed)
                    {
                        QScopedValueRollback lock(restoring, true);
                        if (document()->isUndoAvailable())
                            undo();
                        if (source() != stable)
                            setSource(stable);
                        return;
                    }
                    if (next != stable)
                    {
                        stable = next;
                        Q_EMIT wordingEdited(next);
                    }
                });
    }
    void setBindings(const QHash<QString, CardBinding>& values)
    {
        QScopedValueRollback lock(restoring, true);
        bindings = values;
        document()->markContentsDirty(0, document()->characterCount());
    }
    QString source() const
    {
        return serialize(0, document()->characterCount() - 1, false);
    }
    void setSource(QString value)
    {
        QScopedValueRollback lock(restoring, true);
        stable = value;
        required.clear();
        clear();
        QTextCursor cursor(document());
        for (const auto& part : cardFragments(value))
        {
            if (part.key.isEmpty())
                cursor.insertText(part.text, QTextCharFormat{});
            else
            {
                QTextCharFormat f;
                f.setObjectType(Object);
                f.setProperty(Key, part.key);
                f.setProperty(Prefix, part.prefix);
                f.setProperty(Suffix, part.suffix);
                f.setToolTip(bindings.value(part.key).label);
                cursor.insertText(QString(QChar::ObjectReplacementCharacter), f);
                required.append(part.source());
            }
        }
        cursor.movePosition(QTextCursor::Start);
        setTextCursor(cursor);
        setCurrentCharFormat(QTextCharFormat{});
        document()->clearUndoRedoStacks();
    }
  Q_SIGNALS:
    void wordingEdited(const QString& source);
    void inspected(const QString& key, const QPoint& position);
    void rename(const CardBinding& binding);
};

namespace
{
constexpr int HtmlRole = Qt::UserRole + 1, EditedRole = HtmlRole + 1;
QString cardHtml(const QString& source, const QHash<QString, CardBinding>& bindings)
{
    QString html;
    for (const auto& part : cardFragments(source))
    {
        if (part.key.isEmpty())
            html += part.text.toHtmlEscaped().replace('\n', "<br>");
        else
        {
            auto found = bindings.constFind(part.key);
            const auto value = part.prefix + (found == bindings.cend() ? "?" : found->value) + part.suffix;
            const bool surface = found != bindings.cend() && !found->surfaceId.isEmpty();
            const auto display = part.suffix.isEmpty() ? value : QString(value).replace(' ', QChar::Nbsp);
            html += "<a href=\"" + part.key.toHtmlEscaped() + "\"" +
                    (surface ? QString(" style='text-decoration:none'") : QString()) + ">" + display.toHtmlEscaped() +
                    "</a>";
        }
    }
    return html;
}

class CardDelegate final : public ItemDelegate
{
    QTableWidget* table;
    QPoint origin(QTextDocument& doc, const QRect& rect, const QModelIndex& index, const QColor& color) const
    {
        doc.setDefaultFont(table->font());
        doc.setDocumentMargin(0);
        doc.setDefaultStyleSheet(QString("body, a { color:%1; } a { text-decoration:underline; }").arg(color.name()));
        doc.setHtml("<body>" + index.data(HtmlRole).toString() + "</body>");
        doc.setTextWidth(std::max(1, rect.width() - 16));
        return {rect.left() + 8, rect.top() + std::max(5, (rect.height() - qCeil(doc.size().height())) / 2)};
    }

  public:
    explicit CardDelegate(QTableWidget* owner) : ItemDelegate(owner), table(owner) {}
    QString linkAt(const QModelIndex& index, QPoint pos) const
    {
        if (!index.data(HtmlRole).isValid())
            return {};
        QTextDocument doc;
        const auto top = origin(doc, table->visualRect(index), index, ink());
        return doc.documentLayout()->anchorAt(pos - top);
    }
    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& index) const override
    {
        auto hint = ItemDelegate::sizeHint(opt, index);
        if (index.data(HtmlRole).isValid())
        {
            QTextDocument doc;
            origin(doc, QRect(0, 0, table->columnWidth(index.column()), 0), index, ink());
            hint.setHeight(std::max(hint.height(), qCeil(doc.size().height()) + 11));
        }
        return hint;
    }
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const override
    {
        if (!index.data(HtmlRole).isValid())
            return ItemDelegate::paint(p, opt, index);
        auto clean = opt;
        initStyleOption(&clean, index);
        clean.state &= ~QStyle::State_HasFocus;
        clean.text.clear();
        table->style()->drawControl(QStyle::CE_ItemViewItem, &clean, p, table);
        QTextDocument doc;
        const auto color =
            opt.palette.color(opt.state.testFlag(QStyle::State_Selected) ? QPalette::HighlightedText : QPalette::Text);
        const auto top = origin(doc, opt.rect, index, color);
        p->save();
        p->setClipRect(opt.rect.adjusted(0, 0, 0, -1));
        if (index.data(EditedRole).toBool())
        {
            QRectF stripe(opt.rect);
            stripe.setTop(top.y());
            stripe.setHeight(qMin<qreal>(doc.size().height(), 2 * opt.fontMetrics.height()));
            paintStateStripe(*p, stripe, Qt::LeftEdge, accentColor());
        }
        p->translate(top);
        doc.drawContents(p);
        p->restore();
        paintKeyboardFocus(p, opt, opt.rect);
    }
};

QPair<QString, QString> compareText(const QString& oldText, const QString& currentText,
                                    QList<QPair<int, int>>* additions = nullptr)
{
    static const QRegularExpression words(R"(\s+|[\p{L}\p{N}]+|[^\s\p{L}\p{N}]+)");
    const auto split = [&](const QString& line)
    {
        QStringList list;
        auto matches = words.globalMatch(line);
        while (matches.hasNext())
            list << matches.next().captured();
        return list;
    };
    const auto a = split(oldText), b = split(currentText);
    const auto mark = [](const QString& str, bool old)
    {
        return QString(old ? "<del style='background:#71363b;color:white'>%1</del>"
                           : "<span style='background:#305b42;color:white'>%1</span>")
            .arg(str.toHtmlEscaped());
    };
    if ((a.size() + 1) * (b.size() + 1) > 250000)
    {
        if (additions)
            additions->append({0, int(currentText.size())});
        return {mark(oldText, true), mark(currentText, false)};
    }
    const auto cols = b.size() + 1;
    QVector<int> shared((a.size() + 1) * cols);
    for (auto i = a.size(); i-- > 0;)
        for (auto j = b.size(); j-- > 0;)
            shared[i * cols + j] = a[i] == b[j] ? 1 + shared[(i + 1) * cols + j + 1]
                                                : std::max(shared[(i + 1) * cols + j], shared[i * cols + j + 1]);
    QString oldHtml, newHtml;
    qsizetype i = 0, j = 0;
    int offset = 0;
    while (i < a.size() || j < b.size())
    {
        if (i < a.size() && j < b.size() && a[i] == b[j])
        {
            oldHtml += a[i++].toHtmlEscaped();
            offset += b[j].size();
            newHtml += b[j++].toHtmlEscaped();
        }
        else if (i < a.size() && (j == b.size() || shared[(i + 1) * cols + j] >= shared[i * cols + j + 1]))
            oldHtml += mark(a[i++], true);
        else
        {
            if (additions)
                additions->append({offset, int(b[j].size())});
            offset += b[j].size();
            newHtml += mark(b[j++], false);
        }
    }
    return {oldHtml, newHtml};
}
} // namespace

DocumentationView::DocumentationView(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* strip = new QWidget(this);
    strip->setObjectName("cardToolbar");
    strip->setFixedHeight(SidebarBandHeight + 1);
    addPanelDivider(strip, Qt::BottomEdge);
    auto* bar = new QHBoxLayout(strip);
    bar->setContentsMargins(SidebarControlInset, 0, SidebarControlInset, 1);
    bar->setSpacing(SidebarControlInset);
    layout->addWidget(strip);
    openSizes = new StatusButton("Деталь", this);
    openSizes->setObjectName("openCardDimensions");
    connect(openSizes, &QPushButton::clicked, this,
            [this]
            {
                commitEdit();
                Q_EMIT dimensionsRequested({}, false);
            });
    bar->addWidget(openSizes);
    openSizes->setToolTip(tr("Показать чертёж рядом с картой"));
    showFrames = new StatusButton({}, strip);
    showFrames->setObjectName("showCardFrames");
    showFrames->setToolTip(tr("Показать или скрыть кадры выбранной строки карты"));
    showFrames->hide();
    bar->addWidget(showFrames);
    connect(showFrames, &QPushButton::clicked, this, [this]
    {
        showFrames->setChecked(!showFrames->isChecked());
        updatePreview();
    });
    insertRow = new QPushButton(strip);
    insertRow->setObjectName("addCardRow");
    insertRow->setProperty("toolbarAction", true);
    insertRow->setCursor(Qt::PointingHandCursor);
    connect(insertRow, &QPushButton::clicked, this, [this] { editAddition(false); });
    bar->addWidget(insertRow);
    const auto mover = [this, strip, bar](int direction)
    {
        auto* button = new QPushButton(direction < 0 ? tr("↑") : tr("↓"), strip);
        button->setObjectName(direction < 0 ? "cardMoveUp" : "cardMoveDown");
        button->setProperty("toolbarAction", true);
        button->setToolTip(direction < 0 ? tr("Переместить выше (Alt + ↑)") : tr("Переместить ниже (Alt + ↓)"));
        button->setAccessibleName(button->toolTip());
        button->setFixedWidth(SidebarControlSize);
        connect(button, &QPushButton::clicked, this, [this, direction] { moveAddition(direction); });
        bar->addWidget(button);
        return button;
    };
    moveEarlier = mover(-1);
    moveLater = mover(1);
    review = new QPushButton("Сверить…", this);
    review->setObjectName("reviewCardText");
    bar->addWidget(review);
    connect(review, &QPushButton::clicked, this, &DocumentationView::reviewRow);
    bar->addStretch();
    resetEdits = new QPushButton(this);
    resetEdits->setObjectName("resetCardEdits");
    resetEdits->hide();
    connect(resetEdits, &QPushButton::clicked, this, &DocumentationView::resetCard);
    bar->addWidget(resetEdits);
    zoomButton = new MenuButton({}, strip);
    zoomButton->setObjectName("cardZoom");
    zoomButton->setProperty("toolbarAction", true);
    zoomButton->setCursor(Qt::PointingHandCursor);
    auto* zoomMenu = zoomButton->menu();
    zoomMenu->setObjectName("cardZoomMenu");
    for (const int percent : {70, 75, 90, 100, 110, 125, 150, 175, 200, 250})
    {
        auto* preset = zoomMenu->addAction(QString::number(percent) + " %");
        preset->setData(percent);
        preset->setCheckable(true);
        connect(zoomMenu, &QMenu::aboutToShow, this, [this, preset, percent] { preset->setChecked(zoom == percent); });
        connect(preset, &QAction::triggered, this, [this, percent] { setZoom(percent, table->viewport()->height() / 2); });
    }
    zoomMenu->addSeparator();
    auto* custom = zoomMenu->addAction(tr("Свой масштаб…"));
    custom->setObjectName("cardZoomCustom");
    connect(custom, &QAction::triggered, this, &DocumentationView::startZoomEntry, Qt::QueuedConnection);
    auto* reset = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_0), this);
    reset->setContext(Qt::WidgetWithChildrenShortcut);
    connect(reset, &QShortcut::activated, this, [this] {
        endZoomEntry();
        setZoom(100, table->viewport()->height() / 2);
    });
    bar->addWidget(zoomButton);
    zoomInput = new QLineEdit(this);
    zoomInput->setAccessibleName("Масштаб карты, %");
    zoomInput->setObjectName("cardZoomInput");
    zoomInput->setAlignment(Qt::AlignCenter);
    zoomInput->setValidator(new QRegularExpressionValidator(QRegularExpression(R"(\d{1,3}\s*%?)"), zoomInput));
    zoomInput->hide();
    bar->addWidget(zoomInput);
    notice = new QWidget(this);
    auto* noticeLayout = new QHBoxLayout(notice);
    noticeLayout->setContentsMargins(PanelInset, SidebarControlInset, PanelInset, SidebarControlInset);
    noticeText = new QLabel(notice);
    noticeText->setObjectName("cardCalculationState");
    noticeText->setWordWrap(true);
    noticeLayout->addWidget(noticeText, 1);
    showProblems = new QPushButton(notice);
    showProblems->setObjectName("cardShowProblems");
    noticeLayout->addWidget(showProblems);
    connect(showProblems, &QPushButton::clicked, this, &DocumentationView::problemsRequested);
    noticeDelay = new QTimer(this);
    noticeDelay->setSingleShot(true);
    connect(noticeDelay, &QTimer::timeout, notice, &QWidget::show);
    layout->addWidget(notice);
    notice->hide();
    table = new QTableWidget(0, 2, this);
    workspace = new Splitter(Qt::Horizontal, this);
    workspace->setObjectName("cardWorkspace");
    workspace->setChildrenCollapsible(false);
    workspace->addWidget(table);
    table->setMinimumWidth(300);
    preview = new Splitter(Qt::Vertical, workspace);
    preview->setChildrenCollapsible(false);
    workspace->addWidget(preview);
    workspace->setStretchFactor(0, 1);
    workspace->setStretchFactor(1, 1);
    frames = new QPlainTextEdit(preview);
    frames->setObjectName("cardFrames");
    frames->setAccessibleName(tr("Кадры УП для выбранной строки карты"));
    frames->setReadOnly(true);
    frames->setLineWrapMode(QPlainTextEdit::NoWrap);
    frames->setMinimumHeight(72);
    frames->hide();
    preview->hide();
    layout->addWidget(workspace, 1);
    table->setObjectName("cardRows");
    table->setItemDelegate(new CardDelegate(table));
    table->installEventFilter(this);
    table->viewport()->installEventFilter(this);
    zoomButton->installEventFilter(this);
    zoomInput->installEventFilter(this);
    table->viewport()->setMouseTracking(true);
    table->setAccessibleName("Строки карты");
    table->setHorizontalHeaderLabels({"Операция", "Содержание"});
    table->setShowGrid(false);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    table->horizontalHeader()->setStretchLastSection(true);
    // Qt finishes stretching the text column after the viewport resize event.
    auto* reflow = new QTimer(table);
    reflow->setSingleShot(true);
    connect(reflow, &QTimer::timeout, this, [this] {
        table->resizeRowsToContents();
        updateDiff();
    });
    connect(table->horizontalHeader(), &QHeaderView::sectionResized, reflow, [reflow](int column) {
        if (column == 1)
            reflow->start(0);
    });
    linkTimer = new QTimer(this);
    linkTimer->setSingleShot(true);
    connect(linkTimer, &QTimer::timeout, this, [this] { inspect(pendingLink, linkPosition); });
    connect(table, &QTableWidget::currentCellChanged, this,
            [this](int row)
            {
                if (editor && editRow != row)
                    commitEdit();
                review->setVisible(selected() && selected()->needsReview);
                updateAdditionControls();
                updatePreview();
            });
    updateAdditionControls();
    setZoom(QSettings().value("documentation/zoom", 100).toInt(), 0);
    review->hide();
}

void DocumentationView::setDimensionsWidget(QWidget* view)
{
    if (drawing)
    {
        drawing->hide();
        drawing->setParent(this);
    }
    drawing = view;
    openSizes->setChecked(view);
    openSizes->setToolTip(view ? tr("Скрыть чертёж") : tr("Показать чертёж рядом с картой"));
    if (view)
    {
        preview->insertWidget(0, view);
        view->show();
        preview->show();
        preview->setInitialSizes({3 * height() / 4, height() / 4});
        workspace->setInitialSizes({width() / 2, width() / 2});
    }
    else
        preview->hide();
    updatePreview();
    if (table->currentItem())
        table->scrollToItem(table->currentItem());
}

void DocumentationView::updatePreview()
{
    const auto* row = drawing && current ? selected() : nullptr;
    const Program* program = nullptr;
    const Transition* step = nullptr;
    QStringList surfaces;
    if (row && row->additionId.isEmpty() && (!row->transition.isEmpty() || row->key == "mk/010" || row->key == "mk/020"))
    {
        for (const auto& candidate : std::as_const(programs))
        {
            if (!candidate.verification.ok || candidate.setupId != row->operation)
                continue;
            for (const auto& t : candidate.transitions)
            {
                if (!row->transition.isEmpty() && row->transition != t.id)
                    continue;
                program = &candidate;
                if (!row->transition.isEmpty())
                    step = &t;
                auto id = !t.surface.isEmpty() ? t.surface :
                          t.kind == "face" ? (candidate.setup.flipped ? "back" : "front") : t.sleeveSurface();
                if (t.endChamfer)
                    id += candidate.setup.flipped ? "/backChamfer" : "/frontChamfer";
                if (!id.isEmpty() && !surfaces.contains(id))
                    surfaces.append(id);
                if (t.finishesShoulder)
                    surfaces.append(id + "/shoulder");
            }
            break;
        }
    }
    if (drawing)
        Q_EMIT surfacesChanged(surfaces);
    const bool available = program && (!step || !step->blocks.isEmpty());
    showFrames->setVisible(available);
    if (available)
        showFrames->setText(tr("УП %1").arg(program->setupId));
    if (!available || !showFrames->isChecked())
    {
        frames->hide();
        frames->clear();
        return;
    }
    // A card can be renumbered or rewritten. Use the actual verified lines for this transition.
    auto text = program->text;
    text.replace("\r\n", "\n");
    if (step)
    {
        const auto lines = text.split('\n');
        const QSet<int> blocks(step->blocks.cbegin(), step->blocks.cend());
        QStringList selectedLines;
        for (const auto& move : program->verification.moves)
            if (blocks.contains(move.line) && move.physicalLine > 0 && move.physicalLine <= lines.size())
                selectedLines.append(lines[move.physicalLine - 1].trimmed());
        text = selectedLines.join('\n');
    }
    if (frames->toPlainText() != text)
        frames->setPlainText(text);
    frames->setVisible(!text.isEmpty());
}

const CardRow* DocumentationView::selected() const
{
    const auto* item = table->item(table->currentRow(), 0);
    if (!item)
        return nullptr;
    const auto key = item->data(Qt::UserRole).toString();
    for (const auto& row : document.rows)
        if (row.key == key)
            return &row;
    return nullptr;
}

void DocumentationView::setProject(const Project& project)
{
    noticeDelay->stop();
    notice->hide();
    current = true;
    parameters = project.parameters;
    programs = project.programs;
    document = cardDocument(project);
    review->setEnabled(true);
    resetEdits->setEnabled(true);
    bindings.clear();
    for (const auto& binding : document.bindings)
        bindings.insert(binding.key, binding);
    if (editor)
        editor->setBindings(bindings);
    refreshTable();
}

void DocumentationView::clear()
{
    finishEdit(false);
    linkTimer->stop();
    bindings.clear();
    document = {};
    programs.clear();
    current = false;
    noticeDelay->stop();
    notice->hide();
    parameters = Parameters{};
    refreshTable();
}

void DocumentationView::setCard(int index)
{
    const QString next = index == 1 ? "ОК" : "МК";
    if (card != next)
    {
        commitEdit();
        linkTimer->stop();
        card = next;
        table->horizontalHeaderItem(0)->setText(index == 1 ? tr("Переход") : tr("Операция"));
        refreshTable();
    }
}

void DocumentationView::refreshTable()
{
    const auto* selectedItem = table->item(table->currentRow(), 0);
    const auto previous = selectedItem ? selectedItem->data(Qt::UserRole).toString() : QString{};
    const int scroll = table->verticalScrollBar()->value();
    const QSignalBlocker blocker(table);
    int index = 0, selectedIndex = 0;
    for (const auto& row : document.rows)
    {
        if (row.card != card)
            continue;
        if (index >= table->rowCount())
        {
            table->insertRow(index);
            table->setItem(index, 0, new QTableWidgetItem);
            table->setItem(index, 1, new QTableWidgetItem);
        }
        auto* label = table->item(index, 0);
        label->setData(Qt::UserRole, row.key);
        label->setText(row.operation.isEmpty() || row.label.startsWith(row.operation)
                           ? row.label
                           : row.operation + "  " + row.label);
        label->setData(EditedRole, row.edited || !row.additionId.isEmpty());
        QStringList notes;
        if (!row.error.isEmpty())
            notes << tr("Нужна сверка");
        else if (!row.additionId.isEmpty())
            notes << tr("Добавлено");
        else if (row.edited)
            notes << tr("Изменено");
        if (!row.workplace.isEmpty())
            notes << row.workplace;
        QStringList help;
        if (current && !row.transition.isEmpty())
        {
            const auto passes = bindings.value(row.bindingPrefix + "passes").value.toInt();
            if (passes > 1)
                notes << tr("Проходов — %1").arg(passes);
            help << tr("Операция %1 · переход %2").arg(row.operation).arg(row.transition.section('.', -1).toInt());
        }
        if (!row.error.isEmpty())
            help << row.error;
        if (!row.additionId.isEmpty())
            help << tr("Двойной щелчок — изменить. Alt + ↑ или ↓ — переместить");
        else if (row.edited && row.error.isEmpty())
            help << tr("Правка применена. Формулировка отличается от автотекста.");
        const auto subtitle = notes.join(" · ");
        label->setData(Qt::AccessibleDescriptionRole, row.error.isEmpty() ? subtitle : subtitle + ". " + row.error);
        auto caption = label->text().toHtmlEscaped();
        if (row.key == "ok/setup/" + row.setupKey)
            caption = "<b>" + caption + "</b>";
        label->setData(HtmlRole, caption +
                       (subtitle.isEmpty() ? QString() : "<br><small>" + subtitle.toHtmlEscaped() + "</small>"));
        label->setToolTip(help.join('\n'));
        auto* text = table->item(index, 1);
        text->setText(row.text);
        text->setData(HtmlRole, current && row.error.isEmpty() && row.additionId.isEmpty() ? cardHtml(row.source, bindings)
                                                               : row.text.toHtmlEscaped().replace('\n', "<br>"));
        text->setToolTip(row.error);
        text->setData(Qt::ForegroundRole, row.error.isEmpty() ? QVariant{} : QVariant(rapidColor()));
        if (row.key == previous)
            selectedIndex = index;
        ++index;
    }
    const int changes = resettableKeys().size();
    resetEdits->setText(QString("Сбросить правки (%1)").arg(changes));
    resetEdits->setVisible(changes > 0);
    table->setRowCount(index);
    if (index)
        table->setCurrentCell(selectedIndex, 0);
    layoutRows();
    table->verticalScrollBar()->setValue(scroll);
    review->setVisible(selected() && selected()->needsReview);
    updateAdditionControls();
    updatePreview();
}

void DocumentationView::setPending(int errorCount)
{
    commitEdit();
    linkTimer->stop();
    if (current)
    {
        current = false;
        refreshTable();
        table->viewport()->unsetCursor();
    }
    review->setEnabled(false);
    resetEdits->setEnabled(false);
    showProblems->setVisible(errorCount > 0);
    if (errorCount)
    {
        noticeDelay->stop();
        noticeText->setText(document.rows.isEmpty() ? tr("Карта ещё не сформирована. Исправьте ошибки расчёта.")
                                                    : tr("Показана карта предыдущего расчёта. Чтобы обновить её, исправьте ошибки."));
        showProblems->setText(errorCount == 1 ? tr("К ошибке") : tr("Показать ошибки (%1)").arg(errorCount));
        notice->show();
    }
    else
    {
        noticeText->setText(document.rows.isEmpty() ? tr("Формируется карта…") : tr("Показана предыдущая карта. Идёт пересчёт…"));
        if (notice->isHidden() && !noticeDelay->isActive())
            noticeDelay->start(300);
    }
}

void DocumentationView::beginEdit(int row)
{
    if (editor && editRow == row)
        return;
    commitEdit();
    table->setCurrentCell(row, 1);
    const auto* entry = selected();
    if (!current || !entry || entry->needsReview)
        return;
    if (!entry->additionId.isEmpty())
    {
        editAddition(true);
        return;
    }
    editRow = row;
    editingKey = entry->key;
    original = entry->source;
    auto* box = new QWidget(table);
    box->setAutoFillBackground(true);
    auto* stack = new QVBoxLayout(box);
    stack->setContentsMargins(4, 3, 4, 3);
    stack->setSpacing(3);
    previousText = new QLabel(box);
    previousText->setTextFormat(Qt::RichText);
    previousText->setWordWrap(true);
    stack->addWidget(previousText);
    editor = new CardTextEdit(box);
    editor->setObjectName("cardText");
    editor->setAccessibleName("Содержание");
    editor->setFont(table->font());
    editor->setBindings(bindings);
    editor->setSource(original);
    baseline = editor->toPlainText();
    stack->addWidget(editor);
    table->setCellWidget(row, 1, box);
    editor->installEventFilter(this);
    editor->viewport()->installEventFilter(this);
    connect(editor, &CardTextEdit::inspected, this, &DocumentationView::inspect);
    connect(editor, &CardTextEdit::rename, this, &DocumentationView::renameSurface);
    connect(editor, &CardTextEdit::wordingEdited, this,
            [this]
            {
                updateDiff();
                Q_EMIT draftChanged();
            });
    updateDiff();
    editor->setFocus();
}

void DocumentationView::updateDiff()
{
    if (!editor)
        return;
    QList<QPair<int, int>> changes;
    auto before = compareText(baseline, editor->toPlainText(), &changes).first;
    qsizetype next = 0;
    for (const auto& field : cardFragments(original))
    {
        if (field.key.isEmpty())
            continue;
        auto at = before.indexOf(QChar::ObjectReplacementCharacter, next);
        if (at < 0)
            break;
        auto value = (field.prefix + bindings.value(field.key).value + field.suffix).toHtmlEscaped();
        before.replace(at, 1, value);
        next = at + value.size();
    }
    previousText->setText("<span style='white-space:pre-wrap'>" + before + "</span>");
    previousText->setFont(table->font());
    previousText->setVisible(editor->source() != original);
    QList<QTextEdit::ExtraSelection> selections;
    for (const auto& [pos, length] : changes)
    {
        QTextEdit::ExtraSelection s;
        s.cursor = QTextCursor(editor->document());
        s.cursor.setPosition(pos);
        s.cursor.setPosition(pos + length, QTextCursor::KeepAnchor);
        s.format.setForeground(dark() ? QColor("#91dfa7") : QColor("#206d35"));
        selections.append(s);
    }
    editor->setExtraSelections(selections);
    int width = qMax(40, table->columnWidth(1) - 14);
    editor->document()->setTextWidth(width);
    const int editHeight =
        qMax(editor->fontMetrics().lineSpacing() + 16, qCeil(editor->document()->size().height()) + 12);
    editor->setFixedHeight(editHeight);
    int height = editHeight + 8;
    if (!previousText->isHidden())
        height += previousText->heightForWidth(width) + 4;
    table->setRowHeight(editRow, qMax(height, table->fontMetrics().height() * 2));
    table->doItemsLayout();
    if (auto* box = table->cellWidget(editRow, 1))
        box->layout()->activate();
}

bool DocumentationView::hasDraft() const
{
    return editor && editor->source() != original;
}

void DocumentationView::commitEdit()
{
    finishEdit(true);
}

void DocumentationView::finishEdit(bool accept)
{
    if (!editor)
        return;
    const auto key = editingKey, source = editor->source(), before = original;
    const int row = editRow;
    editor = nullptr;
    previousText = nullptr;
    editRow = -1;
    table->removeCellWidget(row, 1);
    table->resizeRowToContents(row);
    Q_EMIT draftChanged();
    if (accept && source != before)
        for (const auto& entry : document.rows)
            if (entry.key == key)
            {
                if (source == entry.defaultText)
                    Q_EMIT overrideReset(key);
                else
                    Q_EMIT overrideEdited(key, source);
                break;
            }
}

void DocumentationView::hideEvent(QHideEvent* event)
{
    commitEdit();
    linkTimer->stop();
    QWidget::hideEvent(event);
}

void DocumentationView::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange && table && linkTimer)
        setZoom(zoom, table->viewport()->height() / 2);
}

void DocumentationView::layoutRows()
{
    table->setColumnWidth(0, qMin(215 * zoom / 100, qMax(75, table->viewport()->width() * 36 / 100)));
    table->resizeRowsToContents();
    updateDiff();
}

void DocumentationView::setZoom(int percent, int y)
{
    const int row = table->rowAt(y);
    const double fraction =
        row >= 0 ? double(y - table->rowViewportPosition(row)) / qMax(1, table->rowHeight(row)) : 0.;
    zoom = qBound(70, percent, 250);
    QSettings settings;
    if (settings.value("documentation/zoom", 100).toInt() != zoom)
        settings.setValue("documentation/zoom", zoom);
    auto f = font();
    if (f.pixelSize() > 0)
        f.setPixelSize(qMax(1, qRound(f.pixelSize() * zoom / 100.)));
    else
        f.setPointSizeF(f.pointSizeF() * zoom / 100.);
    const auto size =
        f.pixelSize() > 0 ? QString::number(f.pixelSize()) + "px" : QString::number(f.pointSizeF()) + "pt";
    table->setStyleSheet(QStringLiteral("QTableWidget#cardRows, QTableWidget#cardRows QTextEdit, QTableWidget#cardRows "
                                        "QLabel, QTableWidget#cardRows QHeaderView {font-size: %1;}")
                             .arg(size));
    table->setFont(f);
    table->horizontalHeader()->setFont(f);
    if (editor)
        editor->setFont(f);
    zoomButton->setFixedWidth(zoomButton->fontMetrics().horizontalAdvance("250 %") + 44);
    zoomButton->setText(QString::number(zoom) + " %");
    zoomButton->setAccessibleName(tr("Масштаб карты %1 %").arg(zoom));
    zoomButton->setToolTip(tr("Выбрать масштаб карты\nF2 — ввести значение\nCtrl + колесо — изменить на 10 %\nCtrl + 0 — 100 %"));
    layoutRows();
    if (row >= 0)
    {
        auto* scroll = table->verticalScrollBar();
        scroll->setValue(scroll->value() + table->rowViewportPosition(row) + qRound(fraction * table->rowHeight(row)) -
                         y);
    }
}

QStringList DocumentationView::resettableKeys() const
{
    QStringList keys;
    for (const auto& row : document.rows)
        if (row.card == card && row.edited && !row.needsReview)
            keys << row.key;
    return keys;
}

void DocumentationView::resetCard()
{
    if (!current)
        return;
    commitEdit();
    const auto keys = resettableKeys();
    if (keys.isEmpty())
        return;
    if (QMessageBox::question(this, "Сбросить формулировки этой карты",
                              QString("Вернуть автотекст? Изменённых строк в этой карте — %1.").arg(keys.size()),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
        Q_EMIT overridesReset(keys);
}

void DocumentationView::renameSurface(const CardBinding& binding)
{
    QInputDialog dialog(this);
    dialog.setWindowTitle("Переименовать поверхность");
    dialog.setLabelText("Название в проекте");
    dialog.setTextValue(binding.value);
    if (auto* input = dialog.findChild<QLineEdit*>())
        input->setMaxLength(45);
    if (dialog.exec() == QDialog::Accepted && dialog.textValue().trimmed() != binding.value)
        Q_EMIT renameRequested(binding.surfaceId, dialog.textValue().trimmed());
}

void DocumentationView::inspect(const QString& key, const QPoint& position)
{
    const auto it = bindings.constFind(key);
    if (it == bindings.cend())
        return;
    if (!it->sizeId.isEmpty())
        Q_EMIT dimensionsRequested(it->sizeId, it->diameter);
    else
    {
        const auto* row = selected();
        const auto prefix = row && !row->transition.isEmpty() && !it->label.startsWith(row->transition)
                                ? row->transition + " "
                                : QString();
        QToolTip::showText(position, (prefix + it->label + " — " + it->value).toHtmlEscaped(), this);
    }
}

void DocumentationView::startZoomEntry()
{
    zoomButton->setDown(false);
    zoomInput->setFixedSize(zoomButton->size());
    zoomInput->setText(QString::number(zoom));
    zoomButton->hide();
    zoomInput->show();
    zoomInput->setFocus();
    zoomInput->selectAll();
}

void DocumentationView::endZoomEntry()
{
    zoomInput->hide();
    zoomButton->show();
}

bool DocumentationView::eventFilter(QObject* watched, QEvent* e)
{
    if (watched == table && current && e->type() == QEvent::KeyPress)
    {
        const auto* key = static_cast<QKeyEvent*>(e);
        const auto* row = selected();
        if (key->key() == Qt::Key_Insert && key->modifiers() == Qt::NoModifier)
            editAddition(false);
        else if (row && !row->additionId.isEmpty() && key->key() == Qt::Key_Delete)
            removeAddition();
        else if (key->modifiers() == Qt::AltModifier && (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down))
            moveAddition(key->key() == Qt::Key_Up ? -1 : 1);
        else if (row && (key->key() == Qt::Key_F2 || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter))
            beginEdit(table->currentRow());
        else
            return QWidget::eventFilter(watched, e);
        return true;
    }
    if (watched == zoomButton)
    {
        if (e->type() == QEvent::KeyPress)
        {
            const auto key = static_cast<QKeyEvent*>(e)->key();
            if (key == Qt::Key_F2)
            {
                startZoomEntry();
                return true;
            }
        }
    }
    if (watched == zoomInput)
    {
        if (e->type() == QEvent::KeyPress)
        {
            const auto key = static_cast<QKeyEvent*>(e)->key();
            if (key == Qt::Key_Return || key == Qt::Key_Enter)
            {
                const int value = QString(zoomInput->text()).remove('%').trimmed().toInt();
                if (value < 70 || value > 250)
                {
                    zoomInput->selectAll();
                    QToolTip::showText(zoomInput->mapToGlobal(zoomInput->rect().bottomLeft()),
                                       "Введите число от 70 до 250", zoomInput);
                    return true;
                }
                setZoom(value, table->viewport()->height() / 2);
            }
            else if (key != Qt::Key_Escape)
                return false;
            endZoomEntry();
            zoomButton->setFocus();
            return true;
        }
        if (e->type() == QEvent::FocusOut && zoomInput->isVisible())
            endZoomEntry();
    }
    if (editor && watched == editor && e->type() == QEvent::KeyPress)
    {
        auto* key = static_cast<QKeyEvent*>(e);
        if (key->key() == Qt::Key_Escape)
        {
            finishEdit(false);
            table->setFocus();
            return true;
        }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
        {
            if (key->modifiers().testFlag(Qt::ShiftModifier))
            {
                auto c = editor->textCursor();
                if (!c.selectedText().contains(QChar::ObjectReplacementCharacter))
                    c.insertBlock();
                editor->setTextCursor(c);
            }
            else
            {
                commitEdit();
                table->setFocus();
            }
            return true;
        }
    }
    if (e->type() == QEvent::Wheel)
    {
        auto* wheel = static_cast<QWheelEvent*>(e);
        if (wheel->modifiers().testFlag(Qt::ControlModifier))
        {
            const int delta = wheel->angleDelta().y() ? wheel->angleDelta().y() : wheel->pixelDelta().y() * 3;
            wheelRemainder += delta;
            const int steps = wheelRemainder / 120;
            wheelRemainder %= 120;
            if (steps)
                setZoom(zoom + steps * 10, table->viewport()->mapFromGlobal(wheel->globalPosition().toPoint()).y());
            wheel->accept();
            return true;
        }
    }
    if (watched == table->viewport() && e->type() == QEvent::Resize)
        layoutRows();
    if (!current && watched == table->viewport())
        return QWidget::eventFilter(watched, e);
    if (watched == table->viewport() && e->type() == QEvent::ContextMenu)
    {
        const auto* event = static_cast<QContextMenuEvent*>(e);
        const auto pos = event->pos();
        const auto index = table->indexAt(pos);
        if (!index.isValid())
            return false;
        commitEdit();
        table->setCurrentCell(index.row(), index.column());
        const auto binding = bindings.value(static_cast<CardDelegate*>(table->itemDelegate())->linkAt(index, pos));
        QMenu menu(this);
        if (!binding.surfaceId.isEmpty())
            menu.addAction("Переименовать поверхность…", this, [this, binding] { renameSurface(binding); });
        if (const auto* entry = selected())
        {
            menu.addAction(card == "МК" ? tr("Вставить операцию…") : tr("Добавить указание…"), this, [this] { editAddition(false); });
            if (!entry->additionId.isEmpty())
            {
                menu.addAction(tr("Изменить…"), this, [this] { editAddition(true); });
                menu.addAction(tr("Удалить…"), this, &DocumentationView::removeAddition);
            }
            else if (entry->needsReview)
                menu.addAction("Сверить…", this, &DocumentationView::reviewRow);
            else
            {
                const auto key = entry->key;
                auto* reset = menu.addAction("Вернуть автотекст", this, [this, key] { Q_EMIT overrideReset(key); });
                reset->setEnabled(entry->edited);
            }
        }
        menu.exec(event->globalPos());
        return true;
    }
    if (watched == table->viewport() &&
        (e->type() == QEvent::MouseButtonRelease || e->type() == QEvent::MouseMove ||
         e->type() == QEvent::MouseButtonDblClick || e->type() == QEvent::MouseButtonPress))
    {
        const auto* mouse = static_cast<QMouseEvent*>(e);
        const auto pos = mouse->position().toPoint();
        const auto index = table->indexAt(pos);
        if (e->type() == QEvent::MouseButtonPress)
        {
            linkTimer->stop();
            doubleClicked = false;
        }
        else if (e->type() == QEvent::MouseButtonDblClick && mouse->button() == Qt::LeftButton &&
                 (index.column() == 1 || (index.column() == 0 && selected() && !selected()->additionId.isEmpty())))
        {
            linkTimer->stop();
            doubleClicked = true;
            beginEdit(index.row());
            return true;
        }
        else
        {
            const auto key = static_cast<CardDelegate*>(table->itemDelegate())->linkAt(index, pos);
            if (e->type() == QEvent::MouseMove)
                table->viewport()->setCursor(key.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
            else if (mouse->button() == Qt::LeftButton && !key.isEmpty() && !doubleClicked)
            {
                pendingLink = key;
                linkPosition = mouse->globalPosition().toPoint();
                linkTimer->start(QApplication::doubleClickInterval());
            }
        }
    }
    return QWidget::eventFilter(watched, e);
}
void DocumentationView::reviewRow()
{
    const auto* selectedRow = selected();
    if (!selectedRow || !selectedRow->needsReview)
        return;
    const CardRow row = *selectedRow;
    QDialog dialog(this);
    dialog.setWindowTitle("Сверка формулировки");
    auto* layout = new QVBoxLayout(&dialog);
    QString resolved;
    for (const auto& part : cardFragments(row.defaultText))
        resolved += part.key.isEmpty() ? part.text : part.prefix + bindings.value(part.key).value + part.suffix;
    const auto diff = compareText(row.text, resolved);
    auto* comparison = new QTextBrowser(&dialog);
    comparison->setHtml("<b>Было</b><p style='white-space:pre-wrap'>" + diff.first +
                        "</p><b>По текущему проекту</b><p style='white-space:pre-wrap'>" +
                        (row.defaultText.isEmpty() ? "Переход отсутствует." : diff.second) + "</p>");
    layout->addWidget(comparison);
    auto* proposed = new CardTextEdit(&dialog);
    proposed->setObjectName("reviewWording");
    proposed->setBindings(bindings);
    proposed->setSource(row.defaultText);
    if (!row.defaultText.isEmpty())
    {
        layout->addWidget(new QLabel("Итоговая формулировка", &dialog));
        layout->addWidget(proposed);
    }
    else
        proposed->hide();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(row.defaultText.isEmpty() ? "Убрать строку из карты" : "Применить");
    buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.resize(QSize(620, 380).boundedTo(screen()->availableGeometry().size()));
    if (dialog.exec() != QDialog::Accepted)
        return;
    if (proposed->source() == row.defaultText)
        Q_EMIT overrideReset(row.key);
    else
        Q_EMIT overrideEdited(row.key, proposed->source());
}
} // namespace pf::ui
#include "documentation_view.moc"
