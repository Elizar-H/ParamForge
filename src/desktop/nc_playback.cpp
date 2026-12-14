#include "nc_playback.h"
#include "inspection_view.h"
#include "theme.h"
#include <QHBoxLayout>
#include <QPainter>
#include <QScopedValueRollback>
#include <QSpinBox>
#include <QTextBlock>
#include <QToolButton>
#include <algorithm>

namespace pf::ui
{
namespace
{
enum class Command { Previous, Play, Stop, Next };

class FrameRate final : public QSpinBox
{
  public:
    using QSpinBox::QSpinBox;
    QSize minimumSizeHint() const override { return sizeHint(); }
    QSize sizeHint() const override
    {
        return {fontMetrics().horizontalAdvance(QString::number(maximum()) + suffix()) + 32,
                std::max(26, fontMetrics().height() + 10)};
    }
};

class TransportButton final : public QToolButton
{
  public:
    explicit TransportButton(Command value, QWidget* parent) : QToolButton(parent), command(value)
    {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setProperty("flatSelection", true);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
    }
    QSize sizeHint() const override
    {
        const int side = std::max(26, fontMetrics().height() + 10);
        return {side, side};
    }
  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        if (isEnabled() && (isDown() || underMouse() || (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange))))
            p.fillRect(rect(), selection());
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(QRectF(rect()).center());
        p.setPen(Qt::NoPen);
        p.setBrush(!isEnabled() ? muted() : isChecked() ? accentColor() : ink());
        if (command == Command::Stop)
            p.drawRect(QRectF(-5, -5, 10, 10));
        else if (command == Command::Play && isChecked())
        {
            p.drawRect(QRectF(-5, -6, 3.5, 12));
            p.drawRect(QRectF(1.5, -6, 3.5, 12));
        }
        else
        {
            if (command == Command::Previous)
                p.scale(-1, 1);
            if (command != Command::Play)
            {
                p.drawRect(QRectF(4, -5.5, 2, 11));
                p.translate(-1.5, 0);
            }
            p.drawPolygon(QPolygonF{{-4.5, -6}, {5, 0}, {-4.5, 6}});
        }
    }
  private:
    Command command;
};
}

NcPlayback::NcPlayback(QWidget* parent) : QWidget(parent)
{
    setObjectName("ncPlayback");
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(1);
    const auto button = [&](Command command, const char* name, const QString& text)
    {
        auto* b = new TransportButton(command, this);
        b->setObjectName(name);
        b->setToolTip(text);
        b->setAccessibleName(text);
        layout->addWidget(b);
        return b;
    };
    auto* previous = button(Command::Previous, "ncPrevious", tr("Предыдущий кадр"));
    play = button(Command::Play, "ncPlay", tr("Воспроизвести"));
    play->setCheckable(true);
    auto* stop = button(Command::Stop, "ncStop", tr("Остановить"));
    auto* next = button(Command::Next, "ncNext", tr("Следующий кадр"));
    auto* rate = new FrameRate(this);
    rate->setObjectName("ncRate");
    rate->setAccessibleName(tr("Скорость просмотра в кадрах в секунду"));
    rate->setRange(1, 20);
    rate->setValue(3);
    rate->setSuffix(tr(" кадр/с"));
    rate->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    layout->addSpacing(4);
    layout->addWidget(rate);
    timer.setInterval(1000 / rate->value());
    connect(rate, &QSpinBox::valueChanged, this, [this](int value) { timer.setInterval(1000 / value); });
    connect(previous, &QToolButton::clicked, this, [this] { pause(); Q_EMIT stepRequested(false); });
    connect(next, &QToolButton::clicked, this, [this] { pause(); Q_EMIT stepRequested(true); });
    connect(stop, &QToolButton::clicked, this, [this] { pause(); Q_EMIT stopped(); });
    connect(&timer, &QTimer::timeout, this, [this] { Q_EMIT stepRequested(true); });
    connect(play, &QToolButton::toggled, this, [this](bool on)
    {
        play->setToolTip(on ? tr("Пауза") : tr("Воспроизвести"));
        play->setAccessibleName(play->toolTip());
        if (on)
        {
            timer.start();
            Q_EMIT stepRequested(true);
        }
        else
            timer.stop();
    });
}

void NcPlayback::pause()
{
    play->setChecked(false);
}
void NcPlayback::hideEvent(QHideEvent* e)
{
    pause();
    QWidget::hideEvent(e);
}

void InspectionView::moveCodeCursor(int physical)
{
    const QSignalBlocker guard(code);
    const QTextCursor target(code->document()->findBlockByNumber(physical - 1));
    const int margin = code->fontMetrics().height() * 2;
    const auto visible = code->viewport()->rect().adjusted(0, margin, 0, -margin);
    const bool inView = visible.contains(code->cursorRect(target));
    code->setTextCursor(target);
    if (!inView)
        code->centerCursor();
}

void InspectionView::resetPlayback()
{
    if (advancing)
        return;
    playback->pause();
    playbackRows.clear();
    playSelection = false;
}

void InspectionView::stopPlayback()
{
    if (!playSelection)
    {
        clearSelection();
        return;
    }
    resetPlayback();
    activeFrame = 0;
    highlightSelection();
}

void InspectionView::stepPlayback(bool forward)
{
    if (pending || !project || loadedSetup < 0)
    {
        resetPlayback();
        return;
    }
    // Freeze the scope before the first tick. Following the cursor selects a
    // transition, but must not narrow a review of the entire operation to it.
    if (playbackRows.isEmpty())
    {
        const auto& p = project->programs[loadedSetup];
        playSelection = !selected.isEmpty();
        auto blocks = passBlocks;
        if (playSelection && blocks.isEmpty())
            for (const auto& t : p.transitions)
                if (selected.contains(t.id))
                    for (int block : t.blocks)
                        blocks.insert(block);
        auto move = p.verification.moves.cbegin();
        for (auto line = code->document()->begin(); line.isValid(); line = line.next())
        {
            const int physical = line.blockNumber() + 1;
            if (move != p.verification.moves.cend() && move->physicalLine == physical)
            {
                if ((!playSelection || blocks.contains(move->line)) && trajectory->visibleMove(*move))
                    playbackRows.append(physical);
                ++move;
            }
            else if (!playSelection && line.text().startsWith('N'))
                playbackRows.append(physical);
        }
    }
    const auto count = playbackRows.size();
    qsizetype next = forward ? 0 : count - 1;
    if (activeFrame || commandRow)
    {
        const int physical = code->textCursor().blockNumber() + 1;
        const auto begin = playbackRows.cbegin(), end = playbackRows.cend();
        next = forward ? std::upper_bound(begin, end, physical) - begin
                       : std::lower_bound(begin, end, physical) - begin - 1;
        if (forward && next == count && playback->playing())
            next = 0;
    }
    if (next < 0 || next >= count)
    {
        playback->pause();
        return;
    }
    const QScopedValueRollback guard(advancing, true);
    moveCodeCursor(playbackRows[next]);
    selectCodeFrame();
    if (next == count - 1)
        playback->pause();
}
} // namespace pf::ui
