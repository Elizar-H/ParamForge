#include "profile_dimensions.h"
#include "controls.h"
#include "compute/axial_profile.h"
#include "numeric_edit.h"
#include <QAction>
#include <QLabel>
#include <QToolButton>
#include <QRegularExpression>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace pf::ui
{
namespace
{
QString sizeKey(const QString& id, bool diameter)
{
    return id + (diameter ? "/diameter" : "/length");
}
Parameters editorValues(const ProfileSize& s)
{
    Parameters p;
    p.set("nominal", s.nominal);
    p.set("lower", s.lower);
    p.set("upper", s.upper);
    p.set("grade", s.grade);
    return p;
}
QString chamferText(const Chamfer& chamfer)
{
    return localized(chamfer.axial) + (std::abs(chamfer.axial - chamfer.radial) <= 1e-7
        ? QStringLiteral("×45°") : QStringLiteral(" × ") + localized(chamfer.radial));
}
} // namespace

ProfileDimensions::ProfileDimensions(QWidget* page) : DimensionPanel(page)
{
    problemLabel->setObjectName("chamferSizeProblem");
    connect(this, &DimensionPanel::activeDimensionChanged, this, [this](const QString& key)
    {
        const auto* m = measure(key);
        Q_EMIT selectedSizeChanged(m && !m->edge() && !m->surface.isEmpty() ? m->surface : key, m && m->diameter);
    });
    connect(this, &DimensionPanel::editRequested, this, &ProfileDimensions::editMeasure);
    connect(this, &DimensionPanel::numberEdited, this, &ProfileDimensions::editNumber);
    connect(this, &DimensionPanel::designationEdited, this,
            [this](const QString&, const QString& grade) { editGrade(grade); });
}

const ProfileDimensions::Measure* ProfileDimensions::measure(const QString& key) const
{
    const auto it = std::find_if(measures.cbegin(), measures.cend(), [&](const Measure& m) { return m.key == key; });
    return it != measures.cend() ? &*it : nullptr;
}

void ProfileDimensions::setProfile(const TurningProfile& p)
{
    QVector<Measure> next;
    if (p.outer.size() == 1)
    {
        const auto& land = p.outer.first();
        next.append({sizeKey(land.id, false), land.id, "Длина", "L", land.length});
    }
    else if (!p.outer.isEmpty())
        next.append({"total", {}, "Общая длина", "L", {p.total(), 0, 0, {}}, false, false, false});

    for (const auto* chain : {&p.outer, &p.inner})
    {
        const bool inner = chain == &p.inner;
        for (qsizetype i = 0; i < chain->size(); ++i)
        {
            const auto& l = chain->at(i);
            const auto n = QString::number(i + 1);
            const bool groove = !inner && p.externalGroove(l.id);
            const auto name = l.name.isEmpty() ? QString(inner ? "отверстия" : groove ? "канавки" : "шейки") +
                                                     QChar::Nbsp + n
                                               : "«" + l.name + "»";
            const bool recess = l.boreArc.present();
            next.append({sizeKey(l.id, true), l.id, recess ? tr("Диаметр входа") : (groove ? "Диаметр дна " : "Диаметр ") + name,
                         (inner ? "d" : "D") + n, l.diameter, true, inner});
            if (inner || p.outer.size() != 1)
                next.append({sizeKey(l.id, false), l.id, recess ? tr("Глубина до конца дуги") : (groove ? "Ширина " : "Длина ") + name,
                             (inner    ? "h"
                              : groove ? "b"
                                       : "L") +
                                 n,
                             l.length, false, inner, inner && p.derivedBoreLength(l.id)});
            for (const bool front : {true, false})
            {
                const auto& bevel = front ? l.frontChamfer : l.backChamfer;
                if (bevel.present())
                    next.append({l.id + (front ? "/frontChamfer" : "/backChamfer"), l.id,
                                 front ? "Фаска справа" : "Фаска слева", (inner ? "c" : "C") + n, {},
                                 false, inner, false, false, bevel});
            }
            if (l.shoulderRadius > 0)
                next.append({l.id + "/shoulderRadius", l.id, "Радиус галтели", "R" + n,
                             {l.shoulderRadius}, false, false, false, true});
            if (recess)
            {
                next.append({l.id + "/boreArc", l.id, tr("Радиус внутри"), "r" + n,
                             {l.boreArc.radius}, false, true, false, true});
                next.append({l.id + "/boreArcAxial", l.id, tr("Длина дуги по Z"), "a" + n,
                             {l.boreArc.axial}, false, true, false, true});
            }
        }
    }
    const bool rebuild = !std::equal(next.cbegin(), next.cend(), measures.cbegin(), measures.cend(),
                                     [](const Measure& a, const Measure& b) { return a.key == b.key; });
    if (rebuild)
    {
        showChamferProblem({});
        clearRows();
    }
    measures = std::move(next);
    for (qsizetype i = 0; i < measures.size(); ++i)
    {
        const auto& m = measures[i];
        if (rebuild)
        {
            auto* item = addRow({m.key, m.caption + " " + m.symbol, {}, {}});
            if (!m.surface.isEmpty() && !m.calculated && !m.edge())
            {
                auto* rename = new QAction("Переименовать участок", item);
                rename->setObjectName("renameSurface");
                rename->setShortcut(Qt::Key_F2);
                rename->setShortcutContext(Qt::WidgetWithChildrenShortcut);
                rename->setShortcutVisibleInContextMenu(false);
                item->addAction(rename);
                item->setContextMenuPolicy(Qt::ActionsContextMenu);
                connect(rename, &QAction::triggered, this, [this, item, id = m.surface]
                {
                    closeEditor(false);
                    Q_EMIT renameRequested(item, id);
                });
                connect(item, &ParameterRow::nameEdited, this,
                        [this, id = m.surface](const QString& name) { Q_EMIT surfaceRenamed(id, name); });
            }
        }
        auto* item = rows()[i];
        item->setCaption(m.caption, m.symbol);
        item->setToolTip(m.calculated ? "Расчётная длина. Щёлкните, чтобы выбрать участок для пересчёта." : m.caption);
        refreshRow(item, m);
    }
}

void ProfileDimensions::refreshRow(ParameterRow* item, const Measure& m)
{
    if (m.chamfer.present())
    {
        item->dimensionValue->setValue(chamferText(m.chamfer), 0, 0, {});
        item->dimensionValue->setToolTip(tr("Катет для фаски 45° или осевой и радиальный катеты в мм, например 2×1."));
        return;
    }
    item->dimensionValue->setValue(localized(m.size.nominal), m.size.lower, m.size.upper, m.size.grade);
    auto* pane = (editingRow() == item) ? editor() : nullptr;
    if (pane)
        pane->setParameters(editorValues(m.size));
    bool invalid = false;
    for (const auto& field : {QString("nominal"), QString("lower"), QString("upper")})
    {
        const auto it = drafts.constFind(m.key + "/" + field);
        if (it == drafts.cend())
            continue;
        invalid = true;
        if (field == "nominal")
            item->dimensionValue->setNominalText(*it);
        if (pane)
            pane->setDraftText(field, *it);
    }
    item->setError(invalid);
}

void ProfileDimensions::openSize(const QString& id, bool diameter, const QString& field)
{
    const auto key = row(id) ? id :
                     id == "total" ? (row("total") ? id : measures.first().key) : sizeKey(id, diameter);
    editMeasure(key);
    if (editor() && editingRow()->key == key)
        editor()->focusField(field == "upper" ? editor()->upper : field == "lower" ? editor()->lower : editor()->nominal);
}

void ProfileDimensions::editMeasure(const QString& key)
{
    const auto* m = measure(key);
    auto* item = row(key);
    if (!m || !item)
        return;
    showChamferProblem({});
    if (key == "total" || m->calculated)
    {
        Q_EMIT lengthRequested(key, m->surface);
        return;
    }
    const Dimension d{
        "value", "nominal",
        "lower", "upper",
        "grade", m->diameter ? (m->internal ? QStringList{"H", "JS"} : QStringList{"h", "js"}) : QStringList{"IT"}};
    if (editingRow() == item && editor())
    {
        editor()->nominal->setFocus();
        return;
    }
    const Measure current = *m;
    showEditor(item, d, editorValues(current.size));
    if (current.edge())
        editor()->toleranceToggle->hide();
    if (current.chamfer.present())
    {
        auto* input = editor()->nominal;
        input->setObjectName("chamferSizeInput");
        input->setAccessibleName(current.caption);
        input->setToolTip(item->dimensionValue->toolTip());
        input->setText(chamferText(current.chamfer));
        input->setCommittedText(input->text());
        input->selectAll();
        connect(input, &QLineEdit::editingFinished, this, [this, key, input]
        {
            if (!input->isModified() || !editor() || editor()->nominal != input)
                return;
            input->setModified(false);
            if (const auto* latest = measure(key))
                commitChamfer(*latest, input->text());
            if (const auto* accepted = measure(key); accepted && !problemLabel->isVisible())
                input->setCommittedText(chamferText(accepted->chamfer));
        });
        return;
    }
    refreshRow(item, current);
}

void ProfileDimensions::showChamferProblem(const QString& message)
{
    problemLabel->setText(message);
    problemLabel->setVisible(!message.isEmpty());
}

void ProfileDimensions::commitChamfer(const Measure& m, QString text)
{
    text = text.trimmed();
    if (text == chamferText(m.chamfer))
    {
        showChamferProblem({});
        return;
    }
    const bool mm = text.endsWith("мм", Qt::CaseInsensitive) || text.endsWith("mm", Qt::CaseInsensitive);
    if (mm)
        text.chop(2);
    const auto parts = text.split(QRegularExpression(QStringLiteral("[×xXхХ]")));
    const auto number = [](QString s) { return s.trimmed().replace(',', '.').toDouble(); };
    const double axial = number(parts.first());
    const auto second = parts.value(1).trimmed();
    const bool equal = std::abs(m.chamfer.axial - m.chamfer.radial) <= 1e-7;
    const bool at45 = (parts.size() == 1 && equal) || second == "45°" || (equal && !mm && number(second) == 45.);
    const double radial = at45 ? axial : number(second);
    if (parts.size() > 2 || !std::isfinite(axial) || !std::isfinite(radial) || axial <= 0 || radial <= 0)
    {
        showChamferProblem(tr("Введите положительный размер фаски, например 2×45° или 2×1 мм."));
        return;
    }
    Q_EMIT chamferEdited(m.key, {axial, radial});
}

void ProfileDimensions::setDraft(const QString& key, const QString& text, bool invalid)
{
    const auto id = key.left(key.lastIndexOf('/'));
    if (const auto* m = measure(id))
    {
        if (invalid)
            drafts[key] = text;
        else
            drafts.remove(key);
        refreshRow(row(id), *m);
    }
}

void ProfileDimensions::clearDrafts()
{
    closeEditor(false);
    drafts.clear();
    showChamferProblem({});
}

void ProfileDimensions::removeDraft(const QString& key)
{
    if (drafts.remove(key))
        Q_EMIT draftChanged(key, {}, {});
}
void ProfileDimensions::editGrade(const QString& grade)
{
    if (!editingRow())
        return;
    const auto m = *measure(editingRow()->key);
    if (m.edge())
        return;
    auto value = m.size;
    value.grade = grade;
    removeDraft(m.key + "/lower");
    removeDraft(m.key + "/upper");
    Q_EMIT sizeEdited(m.surface, m.diameter, value);
}
void ProfileDimensions::editNominal(const QString& id, bool diameter, const QString& text)
{
    if (const auto* m = measure(sizeKey(id, diameter)); m && !m->calculated)
        updateNumber(*m, "nominal", text);
}

void ProfileDimensions::editNumber(const QString& field, const QString& text)
{
    if (editingRow())
    {
        const auto* m = measure(editingRow()->key);
        if (m && !m->chamfer.present())
            updateNumber(*m, field, text);
    }
}

void ProfileDimensions::updateNumber(Measure m, const QString& field, const QString& text)
{
    bool ok = false;
    const auto input = text.trimmed();
    const auto n = QString(input).replace(',', '.').toDouble(&ok);
    static const QRegularExpression decimal(R"(^[+-]?(?:[0-9]+(?:[.,][0-9]+)?|[.,][0-9]+)$)");
    QString problem;
    if (!ok || !decimal.match(input).hasMatch() || !std::isfinite(n))
        problem = "Введите число.";
    else if (m.arcSize && !m.internal && (n < .001 || n > compute::MaxShoulderFilletRadius))
        problem = tr("Введите радиус от 0,001 до %1 мм.").arg(localized(compute::MaxShoulderFilletRadius));
    else if (field == "nominal" && (n < .001 || n > 10000))
        problem = "Введите размер от 0,001 до 10 000 мм.";
    else if (std::abs(n - roundTo(n, field == "nominal" ? 3 : 4)) > 1e-9)
        problem = field == "nominal" ? "Допустимо три знака после запятой." : "Допустимо четыре знака после запятой.";
    const auto address = m.key + "/" + field;
    if (!problem.isEmpty())
    {
        drafts[address] = text;
        refreshRow(row(m.key), m);
        Q_EMIT draftChanged(address, text, m.caption + ". " + problem);
        return;
    }
    removeDraft(address);
    if (m.arcSize)
    {
        if (field == "nominal")
            Q_EMIT arcSizeEdited(m.key, n);
        return;
    }
    auto value = m.size;
    if (field == "nominal")
        value.nominal = n;
    else
    {
        value.grade.clear();
        (field == "lower" ? value.lower : value.upper) = n;
    }
    Q_EMIT sizeEdited(m.surface, m.diameter, value);
}
} // namespace pf::ui
