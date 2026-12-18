#include "documentation.h"
#include "card_additions.h"
#include "tooling.h"
#include "turning_profile.h"
#include <QRegularExpression>
#include <QUrl>
#include <cmath>
#include <numbers>

namespace pf
{
QString CardFragment::source() const
{
    return key.isEmpty() ? text : prefix + "{{" + key + "}}" + suffix;
}

QVector<CardFragment> cardFragments(const QString& source)
{
    static const QRegularExpression pattern(QStringLiteral(R"(([ØXZ]?)\{\{([^{}\r\n]+)\}\}([ \x{00a0}](?:мм/об|об/мин|м/мин|мм)(?![\p{L}\p{N}]))?)"));
    QVector<CardFragment> parts;
    qsizetype start = 0;
    auto matches = pattern.globalMatch(source);
    while (matches.hasNext())
    {
        const auto match = matches.next();
        if (match.capturedStart() > start)
            parts.append({source.mid(start, match.capturedStart() - start), {}, {}, {}});
        parts.append({{}, match.captured(2), match.captured(1), match.captured(3)});
        start = match.capturedEnd();
    }
    if (start < source.size())
        parts.append({source.mid(start), {}, {}, {}});
    return parts;
}

QJsonObject cardOverrides(const Parameters& p)
{
    return p.json().value("cardOverrides").toObject();
}
void setCardOverride(Parameters& p, const QString& key, const QString& source)
{
    auto values = cardOverrides(p);
    values.insert(key, source);
    p.set("cardOverrides", values);
}
void resetCardOverride(Parameters& p, const QString& key)
{
    auto values = cardOverrides(p);
    values.remove(key);
    p.set("cardOverrides", values);
}
QString cardDimensionKey(const QString& surfaceOrKey, bool diameter, bool profile)
{
    if (!profile)
        return "part." + surfaceOrKey;
    if (surfaceOrKey.isEmpty())
        return "geometry.length";
    return "surface." + QString::fromLatin1(QUrl::toPercentEncoding(surfaceOrKey, {}, ".")) +
           (diameter ? ".diameter" : ".length");
}
namespace
{
QString token(const QString& key)
{
    return "{{" + key + "}}";
}

QString signedValue(double number)
{
    return (number > 0 ? "+" : QString()) + localized(number);
}

QString tolerance(const ProfileSize& size)
{
    QString value = size.grade;
    if (size.upper || size.lower)
        value += (value.isEmpty() ? QString() : " ") +
                 QString("(%1/%2)").arg(signedValue(size.upper), signedValue(size.lower));
    return value;
}

ProfileSize sleeveSize(const Parameters& p, const Dimension& d)
{
    return {p.n(d.nominal), p.n(d.lower), p.n(d.upper), p.s(d.designation)};
}

void addSize(CardDocument& doc, const QString& key, const QString& label, const ProfileSize& size,
             const QString& sizeId, bool diameter)
{
    doc.bindings.append({key, label + ", мм", localized(size.nominal), sizeId, diameter});
    const auto band = tolerance(size);
    doc.bindings.append({key + ".specified", label + " с допуском, мм",
                         localized(size.nominal) + (band.isEmpty() ? QString() : " " + band), sizeId, diameter});
}

void addRow(CardDocument& doc, const QString& key, const QString& card, const QString& op, const QString& label,
            const QString& source, const QString& transition = {}, const QString& bindingPrefix = {})
{
    CardRow row;
    row.key = key;
    row.card = card;
    row.operation = op;
    row.label = label;
    row.defaultText = source;
    row.transition = transition;
    row.bindingPrefix = bindingPrefix;
    doc.rows.append(std::move(row));
}

void describeRoute(CardDocument& doc, const Project& project, const TurningProfile* profile)
{
    for (const auto& op : project.operations)
    {
        if (!op.additionId.isEmpty())
        {
            addRow(doc, "mk/manual/" + op.additionId, "МК", op.code, op.title, op.description);
            doc.rows.last().additionId = op.additionId;
            doc.rows.last().workplace = op.workplace;
            continue;
        }
        QString source;
        if (op.baseCode == "005")
        {
            source = project.parameters.n("stockBore") > 0
                         ? "Принять полую заготовку Ø{{stock.diameter}}/Ø{{stock.bore}}"
                         : "Принять круглый пруток Ø{{stock.diameter}}";
            source += " × {{stock.rawLength}} мм.";
            source += profile
                          ? " Выставить вылет {{stock.overhang}} мм."
                          : " Подрезать передний торец на {{stock.frontAllowance}} мм до длины {{stock.length}} мм.";
        }
        else if (op.baseCode == "010")
        {
            source = "Закрепить заготовку в кулачках. ";
            source += profile ? "Принять за базу {{setup.010.datum}}. Снять припуск {{stock.frontAllowance}} мм. "
                              : "Вылет после подрезки {{stock.preparedOverhang}} мм. Кулачки Z{{stock.jaws}} мм. ";
            if (project.calculations.drillDepth > 0)
                source += "Просверлить осевое отверстие Ø{{stock.drilledBore}} мм под растачивание. ";
            source += "Обработать поверхности по УП {{setup.010.file}}.";
        }
        else if (op.baseCode == "015")
            source = "Отрезать деталь в пределах от Z{{stock.partingFront}} до Z{{stock.partingBack}} мм, "
                     "оставляя {{stock.rearAllowance}} мм на задний торец. Перевернуть и закрепить деталь в мягких "
                     "кулачках за пояс Ø{{stock.gripDiameter}} мм, от {{stock.gripStart}} до {{stock.gripEnd}} мм "
                     "от первого торца.";
        else if (op.baseCode == "020")
            source = "Принять за базу {{setup.020.datum}}. Подрезать торец, выдерживая общую длину "
                     "{{geometry.length}} мм. Обработать поверхности по УП {{setup.020.file}}.";
        else if (profile)
        {
            source = "Проверить размеры и предельные отклонения наружных поверхностей";
            if (!profile->inner.isEmpty())
                source += ", отверстий";
            source += " и общей длины по чертежу.";
        }
        else
            source = "Контролировать размеры по чертежу. Глубину ступени и ширину буртика измерить от "
                     "первого торца вне галтелей R≤0,5 мм.";
        if (profile && (op.baseCode == "010" || op.baseCode == "020"))
        {
            const bool back = op.baseCode == "020";
            QStringList edges;
            for (const auto* chain : {&profile->outer, &profile->inner})
                if (!chain->isEmpty() && (back ? chain->last().backChamfer : chain->first().frontChamfer).present())
                    edges << (chain == &profile->outer ? "{{chamfer.outer}}" : "{{chamfer.inner}}");
            if (!edges.isEmpty())
                source += " Снять " + edges.join(" и ") + " с рабочего торца.";
        }
        addRow(doc, "mk/" + op.baseCode, "МК", op.code, op.title, source);
        if (!profile && op.baseCode == "015")
            addRow(
                doc, "mk/020/clamping", "МК", op.code, "Отрезка и зажим",
                "Ширина отрезного резца {{stock.cutoffWidth}} мм, расстояние до кулачков {{stock.chuckClearance}} мм. "
                "Опереть деталь первым торцом. Карман в кулачках Ø{{stock.pocketDiameter}} мм, глубина "
                "{{stock.pocketDepth}} мм.");
        if (!profile && op.baseCode == "030")
            for (const auto& d : dimensions())
            {
                const auto name = sleeveDimensionLabel(project.parameters, d.nominal);
                const auto captionKey = cardDimensionKey(d.nominal, false, false) + ".caption";
                doc.bindings.append({captionKey, "Наименование размера", name});
                addRow(doc, "mk/030/" + d.nominal, "МК", op.code, name,
                       "Проверить размер «" + token(captionKey) +
                           "»: " + token(cardDimensionKey(d.nominal, false, false) + ".specified") + " мм.");
            }
    }
}

void describeProgram(CardDocument& doc, const Project& project, const Program& program, const TurningProfile* profile)
{
    const auto& p = project.parameters;
    const QString setup = program.setup.flipped ? "020" : "010";
    const auto names = p.json().value("surfaceNames").toObject();
    const auto datum = profile ? profile->datumCaption(program.setup.flipped)
                       : program.setup.flipped ? names.value("face.left").toString("окончательный задний торец")
                                               : names.value("face.right").toString("подготовленный передний торец");
    doc.bindings.append({"setup." + setup + ".datum", program.setupId + " — база установки", datum});
    doc.bindings.append({"setup." + setup + ".file", program.setupId + " — имя УП", program.fileName});
    doc.bindings.append({"setup." + setup + ".operation", "Номер операции с ЧПУ", program.setupId});
    const auto setupText =
        program.setup.flipped ? QString("После отрезки перевернуть и закрепить деталь в мягких кулачках. Принять за "
                                        "базу {{setup.020.datum}}. Осевой припуск {{stock.rearAllowance}} мм.")
        : profile ? QString("Закрепить заготовку с вылетом {{stock.overhang}} мм. Принять за базу {{setup.010.datum}}.")
                  : QString("Закрепить заготовку. Вылет после подрезки {{stock.preparedOverhang}} мм. Кулачки "
                            "Z{{stock.jaws}} мм. Принять за базу {{setup.010.datum}}.");
    addRow(doc, "ok/setup/" + setup, "ОК", setup, "Установка заготовки", setupText);
    if (!profile && !program.setup.flipped)
        addRow(doc, "ok/setup/010/boring", "ОК", setup, "Наладка расточной оправки",
               "Установить расточную оправку Ø{{tool.boringDiameter}} мм, минимальный диаметр отверстия "
               "{{tool.minBore}} мм, "
               "вылет {{tool.overhang}} мм, длина зажима {{tool.clamp}} мм. Привязать корректор к виртуальной вершине, "
               "диаметр отвода X{{tool.clearIn}} мм.");
    for (const auto& t : program.transitions)
    {
        const auto* land = profile ? profile->land(t.surface) : nullptr;
        const SurfaceCut* cut = nullptr;
        if (profile)
            for (const auto& value : profile->cuts)
                if (value.surface == t.surface)
                {
                    cut = &value;
                    break;
                }
        const bool drilling = t.kind == "drill";
        const bool finishingPass = cut ? cut->finishPass : !drilling;
        const QString surfaceId = drilling ? t.surface : land ? land->id : t.kind == "face"
            ? ((program.setup.flipped != (profile && profile->firstEndLeft)) ? "face.left" : "face.right")
            : t.sleeveSurface();
        const QString physical = t.kind == "face" ? surfaceId
            : "surface." + QString::fromLatin1(QUrl::toPercentEncoding(surfaceId, {}, "."));
        const QString edge = t.endChamfer ? ((program.setup.flipped != profile->firstEndLeft) ? ".chamfer.left" : ".chamfer.right") : "";
        const QString suffix = profile ? physical + edge + (t.splitBore ? "." + setup : QString{}) + "." +
                                             (t.finishing ? "finish" : finishingPass ? "rough" : "single")
                                       : t.templateRow.isEmpty() ? t.id : t.templateRow;
        const auto prefix = "step." + suffix + ".";
        const auto value = [&](const QString& name, const QString& label, const QString& text)
        {
            doc.bindings.append({prefix + name, t.id + " " + label, text});
            return token(prefix + name);
        };
        const auto length = [&](const QString& name, const QString& label, double n, const QString& sizeId = {})
        {
            const auto key = value(name, label + ", мм", localized(n));
            doc.bindings.last().sizeId = sizeId;
            return key;
        };
        const auto diameter = length("diameter", "Расчётный диаметр после перехода", t.diameter);
        const auto position = length("zEnd", "Конечная координата Z", t.zEnd);
        const auto startZ = length("zStart", "Начальная координата Z", t.zStart);
        value("feed", "Подача, мм/об", localized(t.feed));
        value("rpm", "Частота вращения, об/мин", localized(t.rpm));
        value("cuttingSpeed", "Скорость резания, м/мин",
              localized(std::numbers::pi * t.rpm * t.referenceDiameter / 1000, 1));
        value("number", "Номер перехода", t.id);
        length("depth", "Глубина резания за проход", t.actualMaximumDepth());
        value("tool", "Инструмент", t.tool);
        const auto tool = drilling ? profile->tool(profile->drilling.tool) : profile && cut ? profile->tool(cut->toolFor(t.finishing)) : nullptr;
        const auto corrector = profile ? t.corrector
                                       : int(p.n(t.kind == "inner"  ? "boringCorrector"
                                                 : t.kind == "body" ? "bodyCorrector"
                                                                    : "outerCorrector"));
        value("corrector", "Корректор", QString::number(corrector));
        if (!drilling)
            length("noseRadius", "Радиус вершины резца", tool ? tool->noseRadius : SleeveNoseRadius);
        const auto toolName = tool                ? tool->name
                              : t.kind == "inner" ? boringTool(p).name
                              : t.kind == "body"  ? bodyToolName(p)
                                                  : turningToolName(p);
        value("toolName", "Наименование инструмента", toolName);
        if (tool && tool->grooveWidth > 0)
            length("insertWidth", "Ширина пластины", tool->grooveWidth);
        value("passes", "Количество проходов", QString::number(t.passCount()));
        const QString label = profile ? profile->label(t.surface)
                                      : names.value(surfaceId).toString(t.title.section(" —", 0, 0));
        const auto nameKey = physical + ".name";
        if (std::none_of(doc.bindings.cbegin(), doc.bindings.cend(), [&](const auto& b) { return b.key == nameKey; }))
            doc.bindings.append({nameKey, "Поверхность", label, {}, false, surfaceId});
        const auto name = token(nameKey);
        const auto phase = t.finishing     ? QString(" окончательно")
                           : finishingPass ? QString(" предварительно")
                                           : QString();
        QString source;
        if (drilling)
        {
            const double fullDepth = profile && profile->blind ? profile->boreDepth(true) : project.calculations.cutLength;
            const auto full = length("fullDepth", "Глубина полного диаметра", fullDepth);
            source = "Сверлить осевое отверстие Ø" + diameter + " мм на глубину " + full +
                     " мм полным диаметром. Координата вершины сверла Z" + position + " мм.";
        }
        else if (t.endChamfer)
        {
            const auto& chamfer = program.setup.flipped ? land->backChamfer : land->frontChamfer;
            const auto sizeId = land->id + (program.setup.flipped ? "/backChamfer" : "/frontChamfer");
            const auto axial = length("chamferAxial", "Осевой катет фаски", chamfer.axial, sizeId);
            const auto radial = length("chamferRadial", "Радиальный катет фаски", chamfer.radial, sizeId);
            source = "Снять" + phase + (t.kind == "inner" ? " входную фаску" : " наружную фаску") +
                     " на поверхности «" + name + "». База — " + token("setup." + setup + ".datum") +
                     ". Осевой катет " + axial + " мм, радиальный катет " + radial + " мм.";
        }
        else if (t.kind == "face")
        {
            source = "Подрезать" + phase + " поверхность «" + name + "».";
            if (std::abs(t.zEnd) > .00001)
                source += " Оставить осевой припуск " + length("axialAllowance", "Припуск на торце", std::abs(t.zEnd)) +
                          " мм.";
            else if (program.setup.flipped)
                source += " Выдержать общую длину {{geometry.length}} мм.";
            else
                source += " Сформировать базовый торец.";
        }
        else
        {
            const auto key = land ? t.surface : t.sleeveSurface();
            const auto nominal = cardDimensionKey(key, true, land != nullptr);
            const auto size = land ? land->diameter : sleeveSize(p, dimension(key));
            source = (t.kind == "inner"    ? "Расточить"
                      : t.kind == "groove" ? "Проточить"
                                           : "Обточить") +
                     phase + " поверхность «" + name + "» до Ø" +
                     (t.finishing || !finishingPass ? token(nominal + ".specified") : diameter) + " мм";
            if (t.splitBore)
                source += program.setup.flipped ? " со второго торца, до стыка с участком {{setup.010.operation}}"
                                                : " с первого торца";
            source += ".";
            if (t.finishing || !finishingPass)
            {
                if (std::abs(t.diameter - size.nominal) > .00001)
                    source += " Расчётный диаметр " + diameter + " мм.";
            }
            const auto radialStock = std::abs(size.aim() - t.diameter) / 2.;
            if (radialStock > .00001)
                source += " Оставить припуск " + length("radialAllowance", "Радиальный припуск", radialStock) +
                          " мм на сторону.";
            if (land)
            {
                const auto [begin, end] = profile->span(t.surface);
                const auto drawingEnd = program.setup.flipped ? profile->total(true) - begin : end;
                const auto workingDepth =
                    length("workingDepth", "Глубина до конца рабочего хода от торца", std::abs(t.zEnd));
                if (land->shoulderRadius > 0)
                {
                    const auto radius = length("shoulderRadius", "Радиус галтели", land->shoulderRadius,
                                               land->id + "/shoulderRadius");
                    source += (t.finishing || !finishingPass ? " Выполнить галтель R" : " Оставить припуск под галтель R")
                            + radius + " мм.";
                }
                if (land->boreArc.present())
                {
                    const auto radius = length("boreArc", "Радиус внутренней дуги", land->boreArc.radius,
                                               land->id + "/boreArc");
                    const auto width = length("boreArcAxial", "Проекция дуги на ось Z", land->boreArc.axial,
                                              land->id + "/boreArcAxial");
                    source += " За входной кромкой расточить по дуге R" + radius + " мм от глубины " +
                              length("arcStart", "Расстояние до начала дуги", roundTo(drawingEnd - land->boreArc.axial)) +
                              " мм на длине " + width + " мм по Z. Конец хода вершины Z" + position + " мм.";
                }
                else if (t.kind == "groove")
                {
                    const auto drawingStart = program.setup.flipped ? profile->total(true) - end : begin;
                    source += " Ширина канавки " + token(cardDimensionKey(t.surface, false, true) + ".specified") +
                              " мм. Стенки на расстоянии " + length("nearWall", "От торца до ближней стенки", drawingStart) +
                              " и " + length("farWall", "От торца до дальней стенки", drawingEnd) + " мм от торца.";
                }
                else
                {
                    if (!t.splitBore && (t.finishing || !finishingPass))
                        source += " Длина участка по чертежу " +
                                  token(cardDimensionKey(t.surface, false, true) + ".specified") + " мм.";
                    const auto start = program.setup.flipped ? profile->total(true) - end : begin;
                    if (t.finishing && t.zStart < 0 && !t.splitBore && start > 0.)
                    {
                        source += " От торца до начала участка " + length("landStart", "Начало участка от торца", start) +
                                  " мм, до конца хода " + workingDepth + " мм.";
                    }
                    else
                        source += " Глубина рабочего хода от торца " + workingDepth + " мм.";
                    if (t.axialAllowance > 0)
                        source +=
                            " Оставить на уступе " + length("axialAllowance", "Припуск на уступе", t.axialAllowance) + " мм.";
                    if (t.finishesShoulder)
                        source += profile->blind && t.surface == profile->inner.last().id
                            ? " Подрезать дно до конуса сверла." : " Подрезать уступ.";
                    if (t.kind == "inner" && tool)
                    {
                        const auto endOfPass = profile->borePassEnd(t.surface, program.setup.flipped, tool->noseRadius,
                                                                    p.n("trimAllowance"));
                        const double runout = std::min(endOfPass.runout, roundTo(-t.zEnd - drawingEnd));
                        if (runout > 0)
                            source += " Перебег вершины резца за уступ " +
                                      length("runout", "Перебег вершины", runout) + " мм.";
                    }
                }
            }
            else
            {
                source += t.zStart == 0 ? " Конец рабочего хода Z" + position + " мм."
                                        : " Рабочий ход от Z" + startZ + " до Z" + position + " мм.";
                if (t.axialAllowance > 0)
                    source += " Оставить на уступе " + length("axialAllowance", "Припуск на уступе", t.axialAllowance) + " мм.";
                if (t.finishesShoulder)
                    source += " Подрезать уступ.";
                if (t.finishing && t.kind == "body")
                    source += " Выдержать ширину буртика {{part.flangeWidth.specified}} мм.";
                if (t.finishing && t.sleeveSurface() == "counterboreDiameter")
                    source += " Выдержать глубину ступени {{part.counterboreDepth.specified}} мм.";
            }
        }
        addRow(doc, "ok/" + suffix, "ОК", setup, t.id + " " + t.title, source, t.id, prefix);
    }
    if (!profile && !program.setup.flipped)
    {
        addRow(doc, "ok/setup/010/inspection", "ОК", setup, "Контроль уступа",
               "Выполнить галтели R≤0,5 мм. Контролировать глубину от первого торца до плоской части уступа.");
    }
    if (program.setup.flipped)
        addRow(doc, "ok/setup/020/control", "ОК", setup, "Завершение обработки",
               "Удалить заусенцы, сохранив размеры детали. Передать деталь на контроль по операции {{inspection.operation}}.");
}

void insertInstructions(CardDocument& doc, const CardAdditions& additions)
{
    QHash<QString, QList<CardAddition>> byAnchor;
    for (const auto& entry : additions)
        if (!entry.route())
            byAnchor[entry.setup + "/" + entry.after].append(entry);
    if (byAnchor.isEmpty())
        return;

    const auto append = [&](const CardAddition& entry, bool missing)
    {
        addRow(doc, entry.key(), "ОК", entry.setup, entry.title, entry.content());
        auto& row = doc.rows.last();
        row.additionId = entry.id;
        if (missing)
            row.error = "Переход отсутствует в этой операции. Выберите новое место для указания или удалите его.";
    };
    const auto generated = std::exchange(doc.rows, {});
    for (const auto& row : generated)
    {
        doc.rows.append(row);
        if (row.card == "ОК")
            for (const auto& entry : byAnchor.take(row.operation + "/" + row.key))
                append(entry, false);
    }
    // Never silently move a note to another setup on a geometry change.
    for (const auto& entry : additions)
        if (!entry.route() && byAnchor.contains(entry.setup + "/" + entry.after))
            append(entry, true);
}

QString resolveRow(const QString& source, const QHash<QString, QString>& values, QString& error)
{
    QString result;
    qsizetype start = 0;
    for (;;)
    {
        const auto open = source.indexOf("{{", start), close = source.indexOf("}}", start);
        if (open < 0 && close < 0)
        {
            result += source.mid(start);
            break;
        }
        if (open < 0 || close < open + 2)
        {
            error = "Незавершённая ссылка на значение.";
            return result + source.mid(start);
        }
        const QString key = source.mid(open + 2, close - open - 2);
        const auto found = values.constFind(key);
        if (found == values.constEnd())
        {
            error = "Недоступно значение: " + key;
        }
        result += QStringView(source).mid(start, open - start);
        result += found == values.constEnd() ? QString("⟨%1⟩").arg(key) : *found;
        start = close + 2;
    }
    if (result.trimmed().isEmpty())
        error = "Введите содержание строки.";
    for (const auto c : result)
        if ((c.unicode() < 32 && c != '\n' && c != '\r' && c != '\t') || c.unicode() == 0xfffe || c.unicode() == 0xffff)
        {
            error = "Текст содержит недопустимый для Word символ.";
            break;
        }
    return result;
}
} // namespace

CardDocument cardDocument(const Project& project)
{
    CardDocument doc;
    const auto& p = project.parameters;
    const auto& c = project.calculations;
    const auto profile = hasProfile(p) ? std::optional(profileOf(p)) : std::nullopt;
    const auto add = [&](const QString& key, const QString& label, double n)
    { doc.bindings.append({key, label + ", мм", localized(n)}); };
    add("geometry.length", "Общая длина", profile ? profile->total() : p.n("length"));
    doc.bindings.last().sizeId = profile ? "total" : "length";
    doc.bindings.append({"drawing.filletLimit", "Максимальный радиус галтели, мм", "R≤0,5"});
    doc.bindings.append({"inspection.operation", "Операция контроля", operationNumber(p, "030")});
    // A changed working end must not leave the old chamfer instructions on an edited route.
    doc.bindings.append({"chamfer.outer", "Наружная фаска на рабочем торце", "наружную фаску"});
    doc.bindings.append({"chamfer.inner", "Входная фаска на рабочем торце", "фаску входа в отверстие"});
    add("stock.diameter", "Диаметр заготовки", p.n("stockDiameter"));
    add("stock.bore", "Диаметр отверстия заготовки", p.n("stockBore"));
    if (c.drillDepth > 0)
        add("stock.drilledBore", "Диаметр после сверления", c.boreEntryDiameter);
    add("stock.rawLength", "Исходная длина заготовки", c.rawStockLength);
    add("stock.length", "Длина заготовки после подрезки", c.stockLength);
    add("stock.frontAllowance", "Припуск переднего торца", p.n("frontFacingAllowance"));
    add("stock.rearAllowance", "Припуск заднего торца", p.n("trimAllowance"));
    add("stock.overhang", "Вылет заготовки", c.stockOverhang);
    add("stock.preparedOverhang", "Вылет после подрезки", -c.jawsFrontZ);
    add("stock.jaws", "Положение кулачков Z", c.jawsFrontZ);
    add("stock.partingFront", "Передняя плоскость отрезки Z", c.partingFrontZ);
    add("stock.partingBack", "Задняя плоскость отрезки Z", c.partingBackZ);
    add("stock.gripStart", "Начало пояса зажима", c.secondClampStart);
    add("stock.gripEnd", "Конец пояса зажима", c.secondClampEnd);
    add("stock.gripDiameter", "Диаметр зажима при переустановке",
        project.programs.size() > 1 ? project.programs[1].setup.gripDiameter : c.softJawPocketDiameter);
    add("stock.cutoffWidth", "Ширина отрезного резца", c.cutoffWidth);
    add("stock.chuckClearance", "Зазор до кулачков", c.chuckClearance);
    if (!profile)
    {
        add("stock.pocketDiameter", "Диаметр кармана кулачков", c.softJawPocketDiameter);
        add("stock.pocketDepth", "Глубина кармана кулачков", c.softJawPocketDepth);
        const auto boring = boringTool(p);
        add("tool.boringDiameter", "Диаметр расточной оправки", boring.diameter);
        add("tool.minBore", "Минимальный диаметр отверстия", boring.minBore);
        add("tool.overhang", "Вылет расточной оправки", p.n("boringOverhang"));
        add("tool.clamp", "Длина зажима оправки", p.n("boringClamp"));
        add("tool.clearIn", "Диаметр отвода расточной оправки", c.clearIn);
    }
    doc.bindings.append({"part.name", "Наименование детали", p.s("partName")});
    doc.bindings.append({"part.material", "Материал", p.s("material")});
    if (profile)
    {
        for (const auto* chain : {&profile->outer, &profile->inner})
            for (const auto& land : *chain)
            {
                const auto label = profile->label(land.id);
                addSize(doc, cardDimensionKey(land.id, true, true), label + " — диаметр", land.diameter, land.id, true);
                addSize(doc, cardDimensionKey(land.id, false, true), label + " — длина", land.length, land.id, false);
            }
    }
    else
        for (const auto& d : dimensions())
            addSize(doc, cardDimensionKey(d.nominal, false, false), sleeveDimensionLabel(p, d.nominal), sleeveSize(p, d), d.nominal,
                    d.nominal.endsWith("Diameter"));
    describeRoute(doc, project, profile ? &*profile : nullptr);
    for (const auto& program : project.programs)
        describeProgram(doc, project, program, profile ? &*profile : nullptr);
    insertInstructions(doc, cardAdditions(p));
    // Resolve the visible number only after matching notes by their original side.
    for (auto& row : doc.rows)
        if (row.card == "ОК")
        {
            row.setupKey = row.operation;
            row.operation = operationNumber(p, row.setupKey);
        }
    QHash<QString, QString> values;
    for (const auto& b : doc.bindings)
        values.insert(b.key, b.value);
    auto overrides = cardOverrides(p);
    QHash<QString, QString> oldNames;
    for (const auto& row : doc.rows)
        for (const auto& part : cardFragments(row.defaultText))
            if (!row.bindingPrefix.isEmpty() && part.key.endsWith(".name"))
                oldNames.insert(row.bindingPrefix + "name", part.key);
    const auto protectedValues = [](const QString& text)
    {
        QStringList keys;
        for (const auto& fragment : cardFragments(text))
            if (!fragment.key.isEmpty())
                keys.append(fragment.source());
        return keys;
    };
    for (auto& row : doc.rows)
    {
        if (!row.additionId.isEmpty())
        {
            row.source = row.text = row.defaultText;
            continue;
        }
        row.defaultText.replace("R≤0,5 мм", "{{drawing.filletLimit}} мм");
        row.edited = overrides.contains(row.key);
        row.source = row.edited ? overrides.take(row.key).toString() : row.defaultText;
        if (row.edited)
        {
            if (row.key.startsWith("mk/030/"))
            {
                const auto id = row.key.section('/', -1);
                const auto caption = token(cardDimensionKey(id, false, false) + ".caption");
                if (!row.source.contains(caption))
                {
                    row.source.replace("«" + field(id).label + "»", "«" + caption + "»");
                    row.source.replace("«" + row.label + "»", "«" + caption + "»");
                }
            }
            QString normalized;
            for (auto fragment : cardFragments(row.source))
            {
                if (oldNames.contains(fragment.key))
                    fragment.key = oldNames.value(fragment.key);
                normalized += fragment.source();
            }
            if (row.defaultText.contains("{{drawing.filletLimit}}"))
                normalized.replace("R≤0,5 мм", "{{drawing.filletLimit}} мм");
            if (row.defaultText.contains("{{inspection.operation}}") && !normalized.contains("{{inspection.operation}}"))
                normalized.replace("по операции 030", "по операции {{inspection.operation}}");
            // Older MK overrides had no binding for the chamfer. Recognize only the old
            // generated sentence after the file name; never rewrite arbitrary user text.
            if (row.key == "mk/010" || row.key == "mk/020")
            {
                const auto prefix = token("setup." + row.key.mid(3) + ".file") + ". Снять ";
                const QString suffix = " с рабочего торца.";
                for (const QString edges : {"{{chamfer.outer}}", "{{chamfer.inner}}", "{{chamfer.outer}} и {{chamfer.inner}}"})
                {
                    auto literal = edges;
                    literal.replace("{{chamfer.outer}}", values.value("chamfer.outer"));
                    literal.replace("{{chamfer.inner}}", values.value("chamfer.inner"));
                    normalized.replace(prefix + literal + suffix, prefix + edges + suffix);
                }
            }
            row.source = normalized;
            row.needsReview = protectedValues(row.source) != protectedValues(row.defaultText);
        }
        row.text = resolveRow(row.source, values, row.error);
        if (row.edited && !row.error.isEmpty())
            row.needsReview = true;
        if (row.needsReview)
            row.error = "Сверьте сохранённую формулировку с текущими данными проекта.";
    }
    for (auto it = overrides.begin(); it != overrides.end(); ++it)
    {
        CardRow row;
        row.key = it.key();
        row.card = row.key.startsWith("mk/") ? "МК" : "ОК";
        row.label = "Отсутствующая строка";
        row.source = it.value().toString();
        row.text = resolveRow(row.source, values, row.error);
        row.edited = row.needsReview = true;
        row.error = "Строка отсутствует в текущем маршруте. Восстановите переход или сбросьте правку.";
        doc.rows.append(std::move(row));
    }
    return doc;
}
} // namespace pf
